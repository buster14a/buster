// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What clang says about a unit beside its code, for wf_equiv (#6249), which includes this file.
//
// Its IR as text (eq_read_ir): where the x86-64 ABI puts the arguments and the result of each function and of each call, which
// calls don't return, and which divisions leave no rest. The report of -Rpass-analysis=stack-frame-layout (eq_read_layout):
// where each local is in its function's frame, and how large it is.
#pragma once

#define BUSTER_EQ_ARGS 40u
#define BUSTER_EQ_TYPES 8192u
#define BUSTER_EQ_GROUPS 4096u

// Where 1 to 64 bits of an argument or a result are.
typedef struct EqPlace EqPlace;
struct EqPlace
{
    uint32_t at; // on the stack: the distance from the first argument there
    char kind;   // 'r' general register, 'x' vector register lane, 'y' lane 1, 's' stack
    uint8_t reg;
    uint8_t width;
    uint8_t lane; // 64-bit lane index (0..7) in a vector register
    bool extends; // to 32 bits
    bool is_signed; // if so
    bool truth;   // it is 0 or 1
};

typedef struct EqSignature EqSignature;
struct EqSignature
{
    EqPlace args[BUSTER_EQ_ARGS];
    EqPlace results[8];
    uint8_t arg_count;
    uint8_t result_count;
    uint8_t vectors; // the vector registers with arguments
    bool variadic;
    bool noreturn;
    bool returns_address; // of the memory it returns a structure in, which is its first argument
    uint32_t returned;    // the size of that structure
    uint32_t align;       // of the arguments on the stack, if one asks for more than 16 bytes
    bool unprototyped;    // declared as f(), so no variadic function may be called by it
    const char* problem;  // why it isn't known, or NULL
};

typedef struct EqIrCall EqIrCall;
struct EqIrCall
{
    const char* callee; // or "*" for one through a pointer
    uint32_t length;
    uint32_t signature;
};

typedef struct EqIrDivision EqIrDivision;
struct EqIrDivision
{
    uint64_t by; // the constant, or 0
    bool exact;
    bool shifts; // clang makes a shift of it
};

typedef struct EqSlot EqSlot;
struct EqSlot
{
    int64_t at; // from the stack pointer at entry, or from where eq_round_address says
    uint64_t bytes;
    uint32_t align; // that it asks for, at least,
    uint32_t most;  // and at most, if clang's report leaves it open (eq_settle_slots)
    bool spill;     // it's for a register, and no local
};

// What the type and the declaration of a local, or of an argument on the stack, ask for.
typedef struct EqIrLocal EqIrLocal;
struct EqIrLocal
{
    const char* name;
    uint64_t bytes;
    uint32_t length;
    uint32_t variable; // the number of its node in clang's debug information, or 0
    uint32_t align;    // at least,
    uint32_t most;     // and at most, if clang doesn't say
    bool argument;
    bool usual; // clang gives an array that alignment, whether the source asks for it or not
};

// A line of the IR's debug information, whose number is its place in the list.
typedef struct EqIrNode EqIrNode;
struct EqIrNode
{
    const char* line;
    uint32_t seen; // in which search
};

typedef struct EqIrFunction EqIrFunction;
struct EqIrFunction
{
    const char* name;
    uint32_t length;
    uint32_t signature;
    uint32_t call_first;
    uint32_t call_count;
    uint32_t division_first;
    uint32_t division_count;
    uint32_t slot_first;
    uint32_t slot_count;
    uint32_t local_first;
    uint32_t local_count;
    uint32_t labels; // distinct destinations of the indirectbr
    uint32_t jump_sites; // indirectbr, tail calls and inline assembly can each emit an indirect jump
    uint8_t features; // bit 0: +avx, bit 1: +avx512f
    bool noreturn;
    bool bit_fields; // it reads or writes some
    bool grows;      // its frame does, by a size that isn't known here
};

typedef struct EqIrType EqIrType;
struct EqIrType
{
    const char* name;
    const char* body;
    uint64_t bytes; // 0 until it is known
    uint32_t length;
    uint32_t align;
};

typedef struct EqIrObject EqIrObject;
struct EqIrObject
{
    const char* name;
    uint32_t length;
    uint32_t align;
    uint64_t bytes; // of its type, or 0 if that isn't known
    bool distances; // it has some between labels
};

typedef struct EqFacts EqFacts;
struct EqFacts
{
    char* ir;
    char* layout;
    WfCorpusVec functions; // by name
    WfCorpusVec signatures;
    WfCorpusVec calls;
    WfCorpusVec divisions;
    WfCorpusVec slots;
    WfCorpusVec locals;
    WfCorpusVec nodes;
    WfCorpusVec types;
    WfCorpusVec objects;
    bool noreturn[BUSTER_EQ_GROUPS]; // which attribute groups say so
    uint8_t features[BUSTER_EQ_GROUPS]; // bit 0: +avx, bit 1: +avx512f
    bool traps;                      // the unit has a __builtin_trap
    bool asks;                       // the source may ask for an alignment somewhere, as far as its text says
    bool tells;                      // the nodes have the variables and their types
    uint32_t searches;               // in the nodes
    char error[128];
};

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

// The end of the name at TEXT, which may be quoted.
static const char* eq_name_end(const char* text)
{
    const char* at = text;
    if (*at == '"')
    {
        for (at += 1; *at != '"' && *at != '\0' && *at != '\n';)
        {
            at += 1;
        }
        at += *at == '"' ? 1 : 0;
    }
    else
    {
        while ((*at >= 'a' && *at <= 'z') || (*at >= 'A' && *at <= 'Z') || (*at >= '0' && *at <= '9') || *at == '_' || *at == '.' || *at == '$' || *at == '-')
        {
            at += 1;
        }
    }
    return at;
}

static bool eq_same_text(const char* a, size_t la, const char* b, size_t lb)
{
    return la == lb && memcmp(a, b, la) == 0;
}

// The size and alignment of a scalar type at *AT, which moves past it. 0 bytes for anything else.
static uint64_t eq_scalar_size(const EqFacts* f, const char** at, uint32_t* align)
{
    static const struct
    {
        const char* text;
        uint8_t bytes;
        uint8_t align;
    } known[] = {
        { "ptr", 8u, 8u },
        { "double", 8u, 8u },
        { "float", 4u, 4u },
        { "half", 2u, 2u },
        { "bfloat", 2u, 2u },
        { "x86_fp80", 16u, 16u },
        { "fp128", 16u, 16u },
    };
    const char* const text = *at;
    uint64_t bytes = 0u;
    if (text[0] == 'i' && text[1] >= '0' && text[1] <= '9')
    {
        char* end = NULL;
        const uint64_t bits = strtoull(text + 1, &end, 10);
        bytes = 1u;
        while (bytes * 8u < bits)
        {
            bytes *= 2u;
        }
        *align = bytes > 16u ? 16u : (uint32_t)bytes;
        *at = end;
    }
    else if (text[0] == '%')
    {
        const char* const end = eq_name_end(text + 1);
        const EqIrType* const types = (const EqIrType*)f->types.data;
        for (uint32_t i = 0u; i < f->types.count && bytes == 0u; i += 1u)
        {
            const bool same = eq_same_text(types[i].name, types[i].length, text + 1, (size_t)(end - text) - 1u);
            bytes = same ? types[i].bytes : 0u;
            *align = same ? types[i].align : *align;
        }
        *at = end;
    }
    for (uint32_t i = 0u; i < sizeof(known) / sizeof(known[0]) && bytes == 0u; i += 1u)
    {
        const size_t length = strlen(known[i].text);
        if (strncmp(text, known[i].text, length) == 0)
        {
            bytes = known[i].bytes;
            *align = known[i].align;
            *at = text + length;
        }
    }
    return bytes;
}

#define BUSTER_EQ_TYPE_NEST 64u

// The size of the type at TEXT, or 0 if it isn't known. An empty structure's is 0 as well, and nothing passes one. Keeps the
// aggregates it is in on a list.
static uint64_t eq_type_size(const EqFacts* f, const char* text, uint32_t* align_out)
{
    struct
    {
        uint64_t bytes;
        uint64_t times;
        uint32_t align;
        char kind; // '{' structure, '<' packed one, '[' array, 'v' vector
    } open[BUSTER_EQ_TYPE_NEST];
    uint32_t depth = 0u;
    uint64_t bytes = 0u;
    uint32_t align = 1u;
    bool ok = true;
    bool have = false; // a type has just ended, BYTES large
    bool more = true;
    while (ok && more)
    {
        while (*text == ' ')
        {
            text += 1;
        }
        const char c = *text;
        const bool starts = !have && (c == '{' || c == '[' || c == '<');
        if (starts)
        {
            const bool packed = c == '<' && text[1] == '{';
            char* end = (char*)(uintptr_t)(text + (packed ? 2 : 1));
            const uint64_t times = c == '[' || (c == '<' && !packed) ? strtoull(end, &end, 10) : 1u;
            ok = depth < BUSTER_EQ_TYPE_NEST;
            if (ok)
            {
                open[depth].bytes = 0u;
                open[depth].times = times;
                open[depth].align = 1u;
                open[depth].kind = packed ? '<' : c == '<' ? 'v' : c;
                depth += 1u;
            }
            text = times != 1u || c == '[' || open[depth - 1u].kind == 'v' ? strstr(end, "x ") : end;
            text = text != NULL && text != end && text[0] == 'x' ? text + 2 : text;
            ok = ok && text != NULL;
            if (ok && *text == '}')
            {
                have = true; // an empty structure
                bytes = 0u;
                align = 1u;
            }
        }
        else if (!have)
        {
            const char* const from = text;
            bytes = eq_scalar_size(f, &text, &align);
            have = true;
            ok = bytes != 0u && text != from;
        }
        else if (depth == 0u)
        {
            more = false;
        }
        else if (open[depth - 1u].kind == '[' || open[depth - 1u].kind == 'v')
        {
            const bool vector = open[depth - 1u].kind == 'v';
            ok = c == (vector ? '>' : ']');
            bytes *= open[depth - 1u].times;
            align = vector ? (uint32_t)(bytes > 64u ? 64u : bytes) : align;
            depth -= 1u;
            text += 1;
        }
        else
        {
            const bool packed = open[depth - 1u].kind == '<';
            const uint64_t to = packed ? 1u : align;
            uint64_t at = (open[depth - 1u].bytes + to - 1u) / to * to;
            open[depth - 1u].bytes = at + bytes;
            open[depth - 1u].align = !packed && align > open[depth - 1u].align ? align : open[depth - 1u].align;
            have = false;
            if (c == ',')
            {
                text += 1;
            }
            else
            {
                ok = c == '}';
                align = open[depth - 1u].align;
                at = open[depth - 1u].bytes;
                bytes = (at + align - 1u) / align * align;
                text += packed ? 2 : 1;
                depth -= 1u;
                have = true;
            }
        }
    }
    *align_out = align;
    return ok ? bytes : 0u;
}

// Every named type's size, once those it holds are known.
static void eq_size_types(EqFacts* f)
{
    EqIrType* const types = (EqIrType*)f->types.data;
    bool more = true;
    while (more)
    {
        more = false;
        for (uint32_t i = 0u; i < f->types.count; i += 1u)
        {
            if (types[i].bytes == 0u)
            {
                types[i].bytes = eq_type_size(f, types[i].body, &types[i].align);
                more = more || types[i].bytes != 0u;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Signatures
// ---------------------------------------------------------------------------

typedef struct EqPlacing EqPlacing;
struct EqPlacing
{
    uint32_t general;
    uint32_t vectors;
    uint32_t stack;
};

static void eq_add_place(EqSignature* sig, EqPlace place)
{
    if (sig->arg_count == BUSTER_EQ_ARGS)
    {
        sig->problem = "a call with many arguments";
    }
    else
    {
        sig->args[sig->arg_count] = place;
        sig->arg_count += 1u;
    }
}

static void eq_add_stack(EqSignature* sig, EqPlacing* p, uint64_t bytes, uint32_t align)
{
    p->stack = (p->stack + align - 1u) / align * align;
    sig->align = align > 16u && align > sig->align ? align : sig->align;
    for (uint64_t i = 0u; i < bytes; i += 8u)
    {
        const uint64_t left = bytes - i;
        uint32_t width = left >= 8u ? 64u : 0u;
        uint32_t at = p->stack + (uint32_t)i;
        eq_add_place(sig, (EqPlace){ .kind = 's', .at = at, .width = (uint8_t)(width != 0u ? width : 8u) });
        for (uint32_t k = 1u; k < left && width == 0u; k += 1u)
        {
            eq_add_place(sig, (EqPlace){ .kind = 's', .at = at + k, .width = 8u });
        }
    }
    p->stack += (uint32_t)((bytes + 7u) / 8u * 8u);
}

// Puts one argument, as clang's IR writes it from TEXT to END, where the ABI wants it.
static void eq_place_argument(const EqFacts* f, EqSignature* sig, EqPlacing* p, const char* text, const char* end, uint8_t features)
{
    static const uint8_t general[6] = { 7u, 6u, 2u, 1u, 8u, 9u };
    char type[256];
    const size_t length = (size_t)(end - text) < sizeof(type) - 1u ? (size_t)(end - text) : sizeof(type) - 1u;
    memcpy(type, text, length);
    type[length] = '\0';
    const char* const byval = strstr(type, " byval(");
    const bool extends = strstr(type, " signext") != NULL || strstr(type, " zeroext") != NULL;
    uint32_t align = 1u;
    const uint64_t bytes = eq_type_size(f, byval != NULL ? byval + 7 : type, &align);
    const uint64_t bits = type[0] == 'i' ? strtoull(type + 1, NULL, 10) : 64u;
    const bool wide_vec = type[0] == '<' && type[1] != '{' && ((bytes == 32u && (features & 1u) != 0u) || (bytes == 64u && (features & 2u) != 0u));
    if (byval != NULL)
    {
        const char* const own = strstr(byval, ") align ");
        const uint32_t wanted = own != NULL ? (uint32_t)strtoul(own + 8, NULL, 10) : align;
        sig->problem = bytes == 0u ? "a structure of unknown size" : sig->problem;
        eq_add_stack(sig, p, bytes, wanted > 8u ? wanted : 8u);
    }
    else if ((type[0] == 'i' && bits <= 64u) || strncmp(type, "ptr", 3u) == 0)
    {
        EqPlace place = { .kind = 'r', .width = (uint8_t)(bits == 1u ? 8u : bits), .extends = extends && bits < 32u, .is_signed = strstr(type, " signext") != NULL, .truth = bits == 1u };
        const char* const hidden = strstr(type, " sret(");
        if (hidden != NULL)
        {
            uint32_t ignored = 1u;
            const uint64_t size = eq_type_size(f, hidden + 6, &ignored);
            sig->returns_address = true;
            sig->returned = size <= UINT32_MAX ? (uint32_t)size : 0u;
        }
        if (p->general < 6u)
        {
            place.reg = general[p->general];
            p->general += 1u;
        }
        else
        {
            place.kind = 's';
            place.at = p->stack;
            p->stack += 8u;
        }
        eq_add_place(sig, place);
    }
    else if (type[0] == 'i' && bits == 128u)
    {
        if (p->general < 5u)
        {
            eq_add_place(sig, (EqPlace){ .kind = 'r', .reg = general[p->general], .width = 64u });
            eq_add_place(sig, (EqPlace){ .kind = 'r', .reg = general[p->general + 1u], .width = 64u });
            p->general += 2u;
        }
        else
        {
            eq_add_stack(sig, p, 16u, 16u);
        }
    }
    else if (strncmp(type, "float", 5u) == 0 || strncmp(type, "double", 6u) == 0 || strncmp(type, "fp128", 5u) == 0 || (type[0] == '<' && type[1] != '{' && (bytes == 8u || bytes == 16u)) || wide_vec)
    {
        const uint8_t width = strncmp(type, "float", 5u) == 0 ? 32u : 64u;
        if (p->vectors < 8u)
        {
            const uint32_t lanes = bytes >= 16u ? (uint32_t)(bytes / 8u) : 1u;
            for (uint32_t lane = 0u; lane < lanes; lane += 1u)
            {
                eq_add_place(sig, (EqPlace){ .kind = lane == 1u ? 'y' : 'x', .reg = (uint8_t)p->vectors, .width = width, .lane = (uint8_t)lane });
            }
            p->vectors += 1u;
        }
        else if (bytes >= 16u)
        {
            eq_add_stack(sig, p, bytes, (uint32_t)bytes);
        }
        else
        {
            eq_add_place(sig, (EqPlace){ .kind = 's', .at = p->stack, .width = width });
            p->stack += 8u;
        }
    }
    else
    {
        sig->problem = "an argument of a type that isn't modelled";
    }
}

static const char* eq_skip_commas(const char* at, const char* end)
{
    uint32_t depth = 0u;
    bool quoted = false;
    while (at < end && !(*at == ',' && depth == 0u && !quoted))
    {
        quoted = *at == '"' ? !quoted : quoted;
        depth += !quoted && (*at == '(' || *at == '[' || *at == '{' || *at == '<') ? 1u : 0u;
        depth -= !quoted && depth != 0u && (*at == ')' || *at == ']' || *at == '}' || *at == '>') ? 1u : 0u;
        at += 1;
    }
    return at;
}

static void eq_place_result(EqSignature* sig, EqPlacing* p, const char* type, size_t length, uint8_t features)
{
    static const uint8_t general[2] = { 0u, 2u };
    const bool group = length > 2u && type[0] == '{';
    const char* at = group ? type + 1 : type;
    const char* const end = type + length - (group ? 1u : 0u);
    uint32_t used = 0u;
    uint32_t vectors = 0u;
    while (at < end && sig->problem == NULL)
    {
        while (at < end && *at == ' ')
        {
            at += 1;
        }
        const char* const stop = eq_skip_commas(at, end);
        const uint64_t bits = *at == 'i' ? strtoull(at + 1, NULL, 10) : 64u;
        const bool is_vec = *at == '<' && at[1] != '{';
        uint32_t vec_align = 1u;
        const EqFacts none = { 0 };
        const uint64_t vec_bytes = is_vec ? eq_type_size(&none, at, &vec_align) : 0u;
        const bool scalar_vec = strncmp(at, "float", 5u) == 0 || strncmp(at, "double", 6u) == 0 || (is_vec && vec_bytes == 8u);
        if (*at == 'i' && bits == 128u)
        {
            sig->results[0] = (EqPlace){ .kind = 'r', .reg = 0u, .width = 64u };
            sig->results[1] = (EqPlace){ .kind = 'r', .reg = 2u, .width = 64u };
            sig->result_count = 2u;
        }
        else if (sig->result_count < 2u && used < 2u && (strncmp(at, "ptr", 3u) == 0 || (*at == 'i' && bits <= 64u)))
        {
            sig->results[sig->result_count] = (EqPlace){ .kind = 'r', .reg = general[used], .width = (uint8_t)(bits == 1u ? 8u : bits), .truth = bits == 1u };
            sig->result_count += 1u;
            used += 1u;
        }
        else if (sig->result_count < 2u && vectors < 2u && scalar_vec)
        {
            sig->results[sig->result_count] = (EqPlace){ .kind = 'x', .reg = (uint8_t)vectors, .width = *at == 'f' ? 32u : 64u };
            sig->result_count += 1u;
            vectors += 1u;
        }
        else if (sig->result_count == 0u && strncmp(at, "fp128", 5u) == 0)
        {
            sig->results[0] = (EqPlace){ .kind = 'x', .reg = 0u, .width = 64u };
            sig->results[1] = (EqPlace){ .kind = 'y', .reg = 0u, .width = 64u };
            sig->result_count = 2u;
        }
        else if (sig->result_count == 0u && is_vec && (vec_bytes == 16u || vec_bytes == 32u || vec_bytes == 64u))
        {
            if (vec_bytes >= 32u && memmem(at, (size_t)(stop - at), " x i128>", 8u) != NULL)
            {
                // Vectors of i128 of 32 bytes or more are returned through a hidden pointer in %rdi.
                sig->returns_address = true;
                sig->returned = (uint32_t)vec_bytes;
                eq_add_place(sig, (EqPlace){ .kind = 'r', .reg = 7u, .width = 64u });
                p->general += 1u;
            }
            else
            {
                // clang returns wide vectors in zmm0 (+avx512f), ymm0..ymm1 (+avx), or xmm0..xmm3 (baseline).
                const uint32_t reg_bytes = vec_bytes == 64u && (features & 2u) != 0u ? 64u : vec_bytes >= 32u && (features & 1u) != 0u ? 32u : 16u;
                const uint32_t regs = (uint32_t)(vec_bytes / reg_bytes);
                const uint32_t lanes = (uint32_t)(reg_bytes / 8u);
                for (uint32_t r = 0u; r < regs; r += 1u)
                {
                    for (uint32_t lane = 0u; lane < lanes; lane += 1u)
                    {
                        sig->results[sig->result_count] = (EqPlace){ .kind = lane == 1u ? 'y' : 'x', .reg = (uint8_t)r, .width = 64u, .lane = (uint8_t)lane };
                        sig->result_count += 1u;
                    }
                }
            }
        }
        else if (strncmp(at, "void", 4u) != 0)
        {
            sig->problem = "a result of a type that isn't modelled";
        }
        at = stop < end ? stop + 1 : end;
    }
}

// Reads the result's type, which ends at END, and the arguments between OPEN and CLOSE.
static EqSignature eq_read_signature(const EqFacts* f, const char* line, const char* end, const char* open, const char* close, uint8_t features)
{
    EqSignature sig = { 0 };
    EqPlacing placing = { 0 };
    while (end > line && end[-1] == ' ')
    {
        end -= 1;
    }
    // The type of a variadic function, or of one without a prototype, comes whole: RESULT (ARGUMENTS).
    if (end > line && end[-1] == ')')
    {
        sig.unprototyped = end - line > 5 && memcmp(end - 5, "(...)", 5u) == 0;
        sig.variadic = !sig.unprototyped && end - line > 4 && memcmp(end - 4, "...", 3u) == 0;
        uint32_t depth = 1u;
        for (end -= 1; end > line && depth != 0u;)
        {
            end -= 1;
            depth += *end == ')' ? 1u : 0u;
            depth -= *end == '(' ? 1u : 0u;
        }
        while (end > line && end[-1] == ' ')
        {
            end -= 1;
        }
    }
    const char* type = end;
    const char last = end > line ? end[-1] : ' ';
    if (last == '}' || last == '>' || last == ']')
    {
        uint32_t depth = 0u;
        do
        {
            type -= 1;
            depth += *type == '}' || *type == '>' || *type == ']' ? 1u : 0u;
            depth -= *type == '{' || *type == '<' || *type == '[' ? 1u : 0u;
        } while (type > line && depth != 0u);
    }
    else
    {
        while (type > line && type[-1] != ' ')
        {
            type -= 1;
        }
    }
    eq_place_result(&sig, &placing, type, (size_t)(end - type), features);
    for (const char* at = open; at < close;)
    {
        while (at < close && *at == ' ')
        {
            at += 1;
        }
        const char* const stop = eq_skip_commas(at, close);
        const bool dots = stop - at == 3 && memcmp(at, "...", 3u) == 0;
        sig.variadic = sig.variadic || (dots && at != open);
        sig.unprototyped = sig.unprototyped || (dots && at == open);
        if (!dots && stop > at)
        {
            eq_place_argument(f, &sig, &placing, at, stop, features);
        }
        at = stop + 1;
    }
    sig.vectors = (uint8_t)placing.vectors;
    return sig;
}

// ---------------------------------------------------------------------------
// The text
// ---------------------------------------------------------------------------

static const char* eq_closing(const char* at, const char* end)
{
    uint32_t depth = 1u;
    bool quoted = false;
    while (at < end && depth != 0u)
    {
        quoted = *at == '"' ? !quoted : quoted;
        depth += !quoted && *at == '(' ? 1u : 0u;
        depth -= !quoted && *at == ')' ? 1u : 0u;
        at += depth != 0u ? 1 : 0;
    }
    return at;
}

// The first '(' from AT on that a name is right before: " @name(" or " %name(". Gives the name.
static const char* eq_find_callee(const char* at, const char* end, const char** name, uint32_t* length)
{
    const char* open = NULL;
    while (at < end && open == NULL)
    {
        if (at[0] == ' ' && (at[1] == '@' || at[1] == '%'))
        {
            const char* const stop = eq_name_end(at + 2);
            if (stop < end && *stop == '(')
            {
                const bool quoted = at[2] == '"';
                open = stop;
                *name = at[1] == '%' ? "*" : at + (quoted ? 3 : 2);
                *length = at[1] == '%' ? 1u : (uint32_t)(stop - *name) - (quoted ? 1u : 0u);
            }
        }
        at += 1;
    }
    return open;
}

// Notes which attribute groups say noreturn or enable AVX / AVX-512. They are at the end of the text.
static void eq_read_groups(EqFacts* f)
{
    const char* line = strstr(f->ir, "\nattributes #");
    while (line != NULL && strncmp(line, "\nattributes #", 13u) == 0)
    {
        const char* const end = strchr(line + 1, '\n');
        const size_t len = end != NULL ? (size_t)(end - line) : strlen(line);
        const unsigned long group = strtoul(line + 13, NULL, 10);
        if (group < BUSTER_EQ_GROUPS)
        {
            f->noreturn[group] = memmem(line, len, " noreturn", 9u) != NULL;
            const bool avx512 = memmem(line, len, "+avx512f", 8u) != NULL;
            const bool avx = avx512 || memmem(line, len, "+avx,", 5u) != NULL || memmem(line, len, "+avx\"", 5u) != NULL || memmem(line, len, "+avx2", 5u) != NULL;
            f->features[group] = (uint8_t)((avx ? 1u : 0u) | (avx512 ? 2u : 0u));
        }
        line = end;
    }
}

static uint8_t eq_group_features(const EqFacts* f, const char* at, const char* end)
{
    uint8_t features = 0u;
    for (; at < end; at += 1)
    {
        const unsigned long group = at[0] == '#' && at[1] >= '0' && at[1] <= '9' ? strtoul(at + 1, NULL, 10) : BUSTER_EQ_GROUPS;
        features |= group < BUSTER_EQ_GROUPS ? f->features[group] : 0u;
    }
    return features;
}

// Whether one of the attribute groups that a line names from AT on says noreturn.
static bool eq_says_noreturn(const EqFacts* f, const char* at, const char* end)
{
    bool found = false;
    for (; at < end && !found; at += 1)
    {
        const unsigned long group = at[0] == '#' && at[1] >= '0' && at[1] <= '9' ? strtoul(at + 1, NULL, 10) : BUSTER_EQ_GROUPS;
        found = group < BUSTER_EQ_GROUPS && f->noreturn[group];
    }
    return found;
}

static int eq_by_ir_name(const void* a, const void* b)
{
    const EqIrFunction* const x = (const EqIrFunction*)a;
    const EqIrFunction* const y = (const EqIrFunction*)b;
    const uint32_t shorter = x->length < y->length ? x->length : y->length;
    const int c = memcmp(x->name, y->name, shorter);
    return c != 0 ? c : (x->length > y->length) - (x->length < y->length);
}

static int eq_by_object_name(const void* a, const void* b)
{
    const EqIrObject* const x = (const EqIrObject*)a;
    const EqIrObject* const y = (const EqIrObject*)b;
    const uint32_t shorter = x->length < y->length ? x->length : y->length;
    const int c = memcmp(x->name, y->name, shorter);
    return c != 0 ? c : (x->length > y->length) - (x->length < y->length);
}

static const EqIrObject* eq_find_object(const EqFacts* f, const char* name, uint32_t length)
{
    const EqIrObject wanted = { .name = name, .length = length };
    return f->objects.count != 0u ? (const EqIrObject*)bsearch(&wanted, f->objects.data, f->objects.count, sizeof(wanted), eq_by_object_name) : NULL;
}

static EqIrFunction* eq_find_function(const EqFacts* f, const char* name, uint32_t length)
{
    const EqIrFunction wanted = { .name = name, .length = length };
    return f->functions.count != 0u ? (EqIrFunction*)bsearch(&wanted, f->functions.data, f->functions.count, sizeof(wanted), eq_by_ir_name) : NULL;
}

static uint32_t eq_add_signature(EqFacts* f, const EqSignature* sig)
{
    EqSignature* const to = (EqSignature*)wf_corpus_vec_add(&f->signatures, 1u, sizeof(*to));
    if (to != NULL)
    {
        *to = *sig;
    }
    return f->signatures.count - 1u;
}

// What the assembler statement `syscall` with the constraints from AT on takes and gives: "={ax},{ax},{di},~{memory}".
// Resolves tied numeric inputs ("0" for "+a" or "=a":"0") and requires {ax} as an input so the syscall number is never dropped.
static EqSignature eq_read_syscall(const char* at)
{
    static const char* const names[] = { "{ax}", "{cx}", "{dx}", "{bx}", "", "", "{si}", "{di}", "{r8}", "{r9}", "{r10}" };
    EqSignature sig = { 0 };
    uint8_t out_regs[8];
    uint32_t out_count = 0u;
    bool has_ax = false;
    bool bad = false;
    bool more = true;
    while (more)
    {
        const size_t length = strcspn(at, ",\"");
        if (at[0] == '~' || length == 0u)
        {
            // clobber or empty
        }
        else if (at[0] == '=')
        {
            const size_t skip = length > 1u && at[1] == '&' ? 2u : 1u;
            uint8_t reg = BUSTER_EQ_NO_REG;
            for (uint8_t i = 0u; i < sizeof(names) / sizeof(names[0]); i += 1u)
            {
                if (names[i][0] != '\0' && eq_same_text(at + skip, length - skip, names[i], strlen(names[i])))
                {
                    reg = i;
                }
            }
            if (reg == BUSTER_EQ_NO_REG || out_count >= 8u)
            {
                bad = true;
            }
            else
            {
                out_regs[out_count] = reg;
                out_count += 1u;
                sig.results[0] = (EqPlace){ .kind = 'r', .reg = reg, .width = 64u };
                sig.result_count += 1u;
            }
        }
        else
        {
            uint8_t reg = BUSTER_EQ_NO_REG;
            if (at[0] >= '0' && at[0] <= '9')
            {
                char* end = NULL;
                const unsigned long idx = strtoul(at, &end, 10);
                if (end == at + length && idx < out_count)
                {
                    reg = out_regs[idx];
                }
            }
            else
            {
                for (uint8_t i = 0u; i < sizeof(names) / sizeof(names[0]); i += 1u)
                {
                    if (names[i][0] != '\0' && eq_same_text(at, length, names[i], strlen(names[i])))
                    {
                        reg = i;
                    }
                }
            }
            if (reg == BUSTER_EQ_NO_REG || sig.arg_count >= BUSTER_EQ_ARGS)
            {
                bad = true;
            }
            else
            {
                sig.args[sig.arg_count] = (EqPlace){ .kind = 'r', .reg = reg, .width = 64u };
                sig.arg_count += 1u;
                has_ax = has_ax || reg == 0u;
            }
        }
        more = at[length] == ',';
        at += length + 1u;
    }
    const bool bad_result = sig.result_count > 1u || (sig.result_count == 1u && sig.results[0].reg != 0u);
    sig.problem = bad || bad_result || !has_ax ? "a system call of another form" : NULL;
    return sig;
}

// Finds the constraint string of an inline-asm syscall statement in LINE..END, or NULL.
static const char* eq_find_syscall(const char* line, const char* end)
{
    const char* found = NULL;
    const char* at = (const char*)memmem(line, (size_t)(end - line), " asm ", 5u);
    if (at != NULL)
    {
        at += 5;
        if (end - at >= 11 && memcmp(at, "sideeffect ", 11u) == 0)
        {
            at += 11;
        }
        if (at < end && *at == '"')
        {
            at += 1;
            while (at < end && (*at == ' ' || *at == '\t' || (end - at >= 3 && at[0] == '\\' && (memcmp(at, "\\0A", 3u) == 0 || memcmp(at, "\\09", 3u) == 0 || memcmp(at, "\\0D", 3u) == 0))))
            {
                at += *at == '\\' ? 3 : 1;
            }
            if (end - at >= 7 && memcmp(at, "syscall", 7u) == 0)
            {
                at += 7;
                while (at < end && (*at == ' ' || *at == '\t' || (end - at >= 3 && at[0] == '\\' && (memcmp(at, "\\0A", 3u) == 0 || memcmp(at, "\\09", 3u) == 0 || memcmp(at, "\\0D", 3u) == 0))))
                {
                    at += *at == '\\' ? 3 : 1;
                }
                if (end - at >= 4 && memcmp(at, "\", \"", 4u) == 0)
                {
                    found = at + 4;
                }
            }
        }
    }
    return found;
}

// Notes what the local NAME of the type at TYPE, or an argument without a name, asks for: the alignment that the line up to END gives it. That is no
// more than the type's own where it is only the usual one, or less. clang aligns an array of 16 bytes or more to 16, whatever it consists of, and
// eq_settle_locals finds whether the source asks for that. A local whose size the code works out has no place in the frame.
static void eq_add_local(EqFacts* f, EqIrFunction* fn, const char* name, uint32_t length, const char* type, const char* end)
{
    const bool argument = name == NULL;
    const uint32_t usual = argument ? 8u : type[0] == '[' ? 16u : 0u;
    const char* const aligned = (const char*)memmem(type, (size_t)(end - type), " align ", 7u);
    const bool fixed = aligned != NULL && memmem(type, (size_t)(aligned - type), ", i64 %", 7u) == NULL && memmem(type, (size_t)(aligned - type), ", i32 %", 7u) == NULL;
    EqIrLocal* const kept = fixed ? (EqIrLocal*)wf_corpus_vec_add(&f->locals, 1u, sizeof(*kept)) : NULL;
    if (kept != NULL)
    {
        uint32_t natural = 1u;
        const uint64_t bytes = eq_type_size(f, type, &natural);
        const uint32_t align = (uint32_t)strtoul(aligned + 7, NULL, 10);
        const uint32_t least = align > usual ? align : natural;
        *kept = (EqIrLocal){ .name = name, .bytes = bytes, .length = length, .align = least, .most = least, .argument = argument, .usual = !argument && align <= usual && align > natural };
        fn->local_count += 1u;
    }
}

// The number behind FIELD, such as ", type: !", in the line up to END, or 0.
static uint32_t eq_node_field(const char* line, const char* end, const char* field)
{
    const char* const at = (const char*)memmem(line, (size_t)(end - line), field, strlen(field));
    return at != NULL ? (uint32_t)strtoul(at + strlen(field), NULL, 10) : 0u;
}

// Notes which variable of the source a local of FN is, if LINE says that.
static void eq_note_variable(EqFacts* f, const EqIrFunction* fn, const char* line, const char* end)
{
    static const char says[] = "#dbg_declare(ptr %";
    const char* const name = line + strspn(line, " ") + sizeof(says) - 1u;
    if (name < end && strncmp(name - (sizeof(says) - 1u), says, sizeof(says) - 1u) == 0)
    {
        const uint32_t length = (uint32_t)(eq_name_end(name) - name);
        EqIrLocal* const locals = (EqIrLocal*)f->locals.data + fn->local_first;
        for (uint32_t i = 0u; i < fn->local_count; i += 1u)
        {
            const bool same = locals[i].length == length && memcmp(locals[i].name, name, length) == 0;
            locals[i].variable = same ? eq_node_field(name + length, end, ", !") : locals[i].variable;
        }
    }
}

// A line inside a function: a local, a jump, a call or a division.
static void eq_read_body_line(EqFacts* f, EqIrFunction* fn, const char* line, const char* end)
{
    // Values have names, and that of a call's result is often %call.
    const char* const calls = (const char*)memmem(line, (size_t)(end - line), " call ", 6u);
    const char* const call = calls != NULL ? calls + 1 : NULL;
    const char* const divide = (const char*)memmem(line, (size_t)(end - line), " sdiv ", 6u);
    const char* const rest = (const char*)memmem(line, (size_t)(end - line), " srem ", 6u);
    const char* const syscall = eq_find_syscall(line, end);
    const char* const start = line + strspn(line, " ");
    const bool jump = strncmp(start, "indirectbr ", 11u) == 0;
    const char* const list = jump ? (const char*)memchr(start, '[', (size_t)(end - start)) : NULL;
    const bool tail = call != NULL && ((call - line >= 6 && memcmp(call - 6, " tail ", 6u) == 0) || (call - line >= 10 && memcmp(call - 10, " musttail ", 10u) == 0));
    const bool assembly = memmem(line, (size_t)(end - line), " asm ", 5u) != NULL;
    fn->jump_sites += jump || tail || assembly ? 1u : 0u;
    fn->bit_fields = fn->bit_fields || memmem(line, (size_t)(end - line), "%bf.load", 8u) != NULL;
    fn->labels = list != NULL ? 0u : fn->labels;
    const char* const local = (const char*)memmem(line, (size_t)(end - line), " = alloca ", 10u);
    eq_note_variable(f, fn, line, end);
    if (local != NULL)
    {
        const char* const name = line + strspn(line, " %");
        eq_add_local(f, fn, name, (uint32_t)(local - name), local + 10, end);
    }
    fn->grows = fn->grows || memmem(line, (size_t)(end - line), "@llvm.stacksave", 15u) != NULL || (memmem(line, (size_t)(end - line), " = alloca ", 10u) != NULL && memmem(line, (size_t)(end - line), ", i64 %", 7u) != NULL);
    for (const char* at = list; at != NULL && at < end; at += strcspn(at, ",]") + 1u)
    {
        // The list ends with a bracket, and a label may be in it twice.
        const char* const name = at + 1;
        const size_t length = strcspn(name, ",]") + 1u;
        const char* const again = name + length < end ? (const char*)memmem(name + length, (size_t)(end - name) - length, name, length - 1u) : NULL;
        const bool twice = again != NULL && (again[length - 1u] == ',' || again[length - 1u] == ']');
        fn->labels += *name == ']' || twice ? 0u : 1u;
        at = name;
    }
    if (divide != NULL || rest != NULL)
    {
        const char* const at = (divide != NULL ? divide : rest) + 6;
        const bool exact = strncmp(at, "exact ", 6u) == 0;
        const char* const type = at + (exact ? 6 : 0);
        // The dividend can be an expression with commas of its own, such as the distance of two symbols.
        const char* comma = type;
        for (uint32_t depth = 0u; comma < end && (*comma != ',' || depth != 0u); comma += 1)
        {
            depth += *comma == '(' ? 1u : 0u;
            depth -= *comma == ')' && depth != 0u ? 1u : 0u;
        }
        comma = comma < end ? comma : NULL;
        const uint64_t bits = type[0] == 'i' ? strtoull(type + 1, NULL, 10) : 128u;
        EqIrDivision d = { .exact = exact };
        d.by = comma != NULL && comma[2] >= '1' && comma[2] <= '9' ? strtoull(comma + 2, NULL, 10) : 0u;
        d.shifts = exact && d.by != 0u && (d.by & (d.by - 1u)) == 0u;
        EqIrDivision* const to = bits <= 64u ? (EqIrDivision*)wf_corpus_vec_add(&f->divisions, 1u, sizeof(d)) : NULL;
        if (to != NULL)
        {
            *to = d;
            fn->division_count += 1u;
        }
    }
    else if (syscall != NULL)
    {
        const EqSignature sig = eq_read_syscall(syscall);
        const EqIrCall c = { .callee = "syscall", .length = 7u, .signature = eq_add_signature(f, &sig) };
        EqIrCall* const to = (EqIrCall*)wf_corpus_vec_add(&f->calls, 1u, sizeof(c));
        if (to != NULL)
        {
            *to = c;
            fn->call_count += 1u;
        }
    }
    else if (call != NULL && call > line && call[-1] == ' ' && !assembly)
    {
        EqIrCall c = { 0 };
        const char* const open = eq_find_callee(call + 4, end, &c.callee, &c.length);
        const bool intrinsic = c.length > 5u && memcmp(c.callee, "llvm.", 5u) == 0;
        if (open != NULL && !intrinsic)
        {
            const char* const close = eq_closing(open + 1, end);
            const char* before = open;
            while (before > call && *before != '@' && *before != '%')
            {
                before -= 1;
            }
            EqSignature sig = eq_read_signature(f, call + 5, before, open + 1, close, (uint8_t)(fn->features | eq_group_features(f, close, end)));
            sig.noreturn = eq_says_noreturn(f, close, end);
            c.signature = eq_add_signature(f, &sig);
            EqIrCall* const to = (EqIrCall*)wf_corpus_vec_add(&f->calls, 1u, sizeof(c));
            if (to != NULL)
            {
                *to = c;
                fn->call_count += 1u;
            }
        }
        f->traps = f->traps || (intrinsic && c.length == 9u && memcmp(c.callee, "llvm.trap", 9u) == 0);
    }
}

#define BUSTER_EQ_IS_BOOL "eq.is.bool" // no name of C's

// Where clang loads a _Bool, its IR asks whether the byte isn't 0, and calls the answer loadedv (EmitFromMemory in its CGExpr.cpp). A byte
// other than 0 or 1 is no value of the type (C17 6.2.6.1p5). Its sanitizer checks that, but not for an _Atomic one. So OUT gets the IR with
// a call behind each such test, which is given the byte, and clang compiles that. The call does nothing. Where the walk comes to it in
// clang's code, it learns that the byte is 0 or 1 (eq_learn_bool). Returns the number of calls.
static uint32_t eq_mark_bools(const char* ir, FILE* out)
{
    static const char name[] = "  %loadedv"; // and a number, and .i with a number for each function that was written out around it
    static const char test[] = " = icmp ne i8 ";
    static const char digits[] = "0123456789";
    uint32_t count = 0u;
    for (const char* line = ir; *line != '\0';)
    {
        const size_t length = strcspn(line, "\n");
        const char* const end = line + length;
        const bool named = strncmp(line, name, sizeof(name) - 1u) == 0;
        const char* is = named ? line + sizeof(name) - 1u : line;
        is += named ? strspn(is, digits) : 0u;
        while (named && strncmp(is, ".i", 2u) == 0)
        {
            is += 2u + strspn(is + 2, digits);
        }
        const char* const byte = named && strncmp(is, test, sizeof(test) - 1u) == 0 ? is + sizeof(test) - 1u : NULL;
        const char* const rest = byte != NULL ? (const char*)memmem(byte, (size_t)(end - byte), ", 0", 3u) : NULL;
        fwrite(line, 1u, length, out);
        fputc('\n', out);
        if (rest != NULL && (rest + 3 == end || rest[3] == ','))
        {
            fprintf(out, "  call void @" BUSTER_EQ_IS_BOOL "(i8 zeroext %.*s)%.*s\n", (int)(rest - byte), byte, (int)(end - rest) - 3, rest + 3);
            count += 1u;
        }
        line = *end == '\n' ? end + 1 : end;
    }
    fprintf(out, "declare void @" BUSTER_EQ_IS_BOOL "(i8 zeroext)\n");
    return count;
}

// Adds the node NUMBER to those that a search still has to look at, if it is new to that. Returns false if there is no such node, or no room.
#define BUSTER_EQ_TYPE_NODES 4096u
static bool eq_reach_node(EqFacts* f, uint32_t number, uint32_t* todo, uint32_t* count)
{
    EqIrNode* const node = number < f->nodes.count ? &((EqIrNode*)f->nodes.data)[number] : NULL;
    const bool fresh = node != NULL && node->seen != f->searches;
    const bool ok = node != NULL && (!fresh || *count < BUSTER_EQ_TYPE_NODES);
    if (fresh && ok)
    {
        node->seen = f->searches;
        todo[*count] = number;
        *count += 1u;
    }
    return ok;
}

// The largest alignment that the source asks for in the type of the variable VARIABLE, or 0: for a name of the type, a member, an element, and what those
// consist of, but not for what a pointer leads to. UINT32_MAX if clang doesn't say.
static uint32_t eq_type_asks(EqFacts* f, uint32_t variable)
{
    uint32_t todo[BUSTER_EQ_TYPE_NODES];
    uint32_t count = 0u;
    uint32_t most = 0u;
    f->searches += 1u;
    bool known = variable != 0u && eq_reach_node(f, variable, todo, &count);
    for (uint32_t i = 0u; i < count && known; i += 1u)
    {
        const char* const line = ((const EqIrNode*)f->nodes.data)[todo[i]].line;
        const char* const end = line + strcspn(line, "\n");
        const char* const list = (const char*)memmem(line, (size_t)(end - line), " !{", 3u);
        const uint32_t align = i != 0u ? eq_node_field(line, end, ", align: ") / 8u : 0u; // the variable's own is another matter
        const uint32_t type = eq_node_field(line, end, i == 0u ? ", type: !" : ", baseType: !");
        const uint32_t elements = eq_node_field(line, end, ", elements: !");
        const bool leaf = memmem(line, (size_t)(end - line), "DW_TAG_pointer_type", 19u) != NULL || memmem(line, (size_t)(end - line), "DW_TAG_enumeration_type", 23u) != NULL;
        known = memmem(line, (size_t)(end - line), "DIFlagFwdDecl", 13u) == NULL;
        most = align > most ? align : most;
        known = known && (leaf || type == 0u || eq_reach_node(f, type, todo, &count)) && (leaf || elements == 0u || eq_reach_node(f, elements, todo, &count));
        for (const char* at = list != NULL ? list + 3 : end; at < end && known; at += 1)
        {
            known = *at != '!' || eq_reach_node(f, (uint32_t)strtoul(at + 1, NULL, 10), todo, &count);
        }
    }
    return known ? most : UINT32_MAX;
}

// Finds which of the arrays that clang aligns to 16 in any case ask for that. The IR has the variables and types if the unit's text says
// `align` or `Align` anywhere, without which none can. If the IR should have them and hasn't, all of these arrays may ask for it.
static void eq_settle_locals(EqFacts* f)
{
    EqIrLocal* const locals = (EqIrLocal*)f->locals.data;
    for (uint32_t i = 0u; i < f->locals.count && (f->asks || f->tells); i += 1u)
    {
        EqIrLocal* const l = &locals[i];
        if (l->usual)
        {
            const char* const line = l->variable < f->nodes.count ? ((const EqIrNode*)f->nodes.data)[l->variable].line : "";
            const uint32_t own = l->variable != 0u ? eq_node_field(line, line + strcspn(line, "\n"), ", align: ") / 8u : 0u;
            const uint32_t type = f->tells ? eq_type_asks(f, l->variable) : UINT32_MAX;
            l->align = own > l->align ? own : l->align;
            l->most = type == UINT32_MAX ? 16u : type > l->align ? type : l->align;
        }
    }
}

// Reads clang's IR, which becomes F's own.
static void eq_read_ir(EqFacts* f, char* ir)
{
    f->ir = ir;
    eq_read_groups(f);
    EqIrFunction fn = { 0 };
    bool inside = false;
    bool sized = false;
    for (const char* line = ir; line != NULL && *line != '\0';)
    {
        const char* const newline = strchr(line, '\n');
        const char* const end = newline != NULL ? newline : line + strlen(line);
        const bool defines = strncmp(line, "define ", 7u) == 0;
        if (line[0] == '%')
        {
            const char* const stop = eq_name_end(line + 1);
            if (strncmp(stop, " = type ", 8u) == 0 && f->types.count < BUSTER_EQ_TYPES)
            {
                EqIrType* const t = (EqIrType*)wf_corpus_vec_add(&f->types, 1u, sizeof(*t));
                if (t != NULL)
                {
                    *t = (EqIrType){ .name = line + 1, .length = (uint32_t)(stop - line) - 1u, .body = stop + 8, .align = 1u };
                }
            }
        }
        else if (line[0] == '@')
        {
            const char* const stop = eq_name_end(line + 1);
            const char* const align = (const char*)memmem(line, (size_t)(end - line), ", align ", 8u);
            EqIrObject* const o = align != NULL ? (EqIrObject*)wf_corpus_vec_add(&f->objects, 1u, sizeof(*o)) : NULL;
            if (!sized)
            {
                eq_size_types(f); // the types come first
                sized = true;
            }
            if (o != NULL)
            {
                const bool quoted = line[1] == '"';
                const char* const kind = (const char*)memmem(line, (size_t)(align - line), " global ", 8u);
                const bool weak = memmem(line, (size_t)(align - line), "extern_weak", 11u) != NULL; // there may be none
                uint32_t ignored = 1u;
                const bool distances = memmem(line, (size_t)(end - line), "ptrtoint (ptr blockaddress(", 27u) != NULL;
                *o = (EqIrObject){ .name = line + (quoted ? 2 : 1), .length = (uint32_t)(stop - line) - (quoted ? 3u : 1u), .align = (uint32_t)strtoul(align + 8, NULL, 10), .distances = distances, .bytes = kind != NULL && !weak ? eq_type_size(f, kind + 8, &ignored) : 0u };
            }
        }
        else if (defines || strncmp(line, "declare ", 8u) == 0)
        {
            const char* const open = eq_find_callee(line, end, &fn.name, &fn.length);
            if (open != NULL)
            {
                if (!sized)
                {
                    eq_size_types(f);
                    sized = true;
                }
                const char* const close = eq_closing(open + 1, end);
                const char* before = open;
                while (before > line && *before != '@')
                {
                    before -= 1;
                }
                fn.features = eq_group_features(f, close, end);
                const EqSignature sig = eq_read_signature(f, line, before, open + 1, close, fn.features);
                fn.signature = eq_add_signature(f, &sig);
                fn.noreturn = eq_says_noreturn(f, close, end);
                fn.call_first = f->calls.count;
                fn.call_count = 0u;
                fn.division_first = f->divisions.count;
                fn.local_first = f->locals.count;
                fn.local_count = 0u;
                fn.division_count = 0u;
                fn.bit_fields = false;
                fn.labels = 0u;
                fn.jump_sites = 0u;
                fn.grows = false;
                for (const char* at = line; defines && at != NULL;)
                {
                    at = (const char*)memmem(at, (size_t)(close - at), " byval(", 7u);
                    at = at != NULL ? at + 7 : NULL;
                    if (at != NULL)
                    {
                        eq_add_local(f, &fn, NULL, 0u, at, close);
                    }
                }
                inside = defines;
                EqIrFunction* const to = (EqIrFunction*)wf_corpus_vec_add(&f->functions, 1u, sizeof(fn));
                if (to != NULL)
                {
                    *to = fn;
                }
            }
        }
        else if (inside && line[0] == '}')
        {
            inside = false;
        }
        else if (line[0] == '!' && line[1] >= '0' && line[1] <= '9')
        {
            EqIrNode* const node = strtoul(line + 1, NULL, 10) == f->nodes.count ? (EqIrNode*)wf_corpus_vec_add(&f->nodes, 1u, sizeof(*node)) : NULL;
            if (node != NULL)
            {
                *node = (EqIrNode){ .line = line };
            }
            f->tells = f->tells || (memmem(line, (size_t)(end - line), "!DICompileUnit(", 15u) != NULL && memmem(line, (size_t)(end - line), "emissionKind: FullDebug", 23u) != NULL);
        }
        else if (inside && f->functions.count != 0u)
        {
            eq_read_body_line(f, &((EqIrFunction*)f->functions.data)[f->functions.count - 1u], line, end);
        }
        line = newline != NULL ? newline + 1 : NULL;
    }
    eq_settle_locals(f);
    if (f->functions.count != 0u)
    {
        qsort(f->functions.data, f->functions.count, sizeof(EqIrFunction), eq_by_ir_name);
    }
    if (f->objects.count != 0u)
    {
        qsort(f->objects.data, f->objects.count, sizeof(EqIrObject), eq_by_object_name);
    }
    if (f->functions.failed || f->signatures.failed || f->calls.failed || f->divisions.failed || f->types.failed || f->objects.failed)
    {
        snprintf(f->error, sizeof(f->error), "out of memory");
    }
}

// Whether the COUNT locals of the IR can be the slots from FROM on: they are as large, as far as that is known.
static bool eq_locals_fit(const EqSlot* slots, uint32_t from, const EqIrLocal* locals, uint32_t count)
{
    uint32_t i = 0u;
    while (i < count && slots[from + i].at < 0 && !slots[from + i].spill && (locals[i].bytes == 0u || slots[from + i].bytes == locals[i].bytes))
    {
        i += 1u;
    }
    return i == count;
}

// Finds what each slot of FN asks for, which isn't what clang gave it: a local gets more than it asks for if clang's code copies it with
// aligned moves, say. -O0's frame has the registers that the function saves, then the locals of the IR in their order, and then temporaries of
// clang's own, which ask for nothing. So the locals are where slots of their sizes follow each other. If that is so at several places, each slot
// gets the least and the most that it asks for at any of them. If it is nowhere, and for arguments, which the caller has put there, all of a slot's
// size count.
static void eq_settle_slots(const EqFacts* f, const EqIrFunction* fn)
{
    EqSlot* const slots = (EqSlot*)f->slots.data + fn->slot_first;
    const EqIrLocal* const all = (const EqIrLocal*)f->locals.data + fn->local_first;
    uint32_t arguments = 0u;
    while (arguments < fn->local_count && all[arguments].argument)
    {
        arguments += 1u;
    }
    const EqIrLocal* const locals = all + arguments;
    const uint32_t count = fn->local_count - arguments;
    const uint32_t first = fn->slot_count != 0u && slots[0].at == -8 ? 1u : 0u; // that is where rbp is
    uint32_t fits = 0u;
    for (uint32_t k = 0u; k < fn->slot_count; k += 1u)
    {
        slots[k].most = 0u;
    }
    for (uint32_t from = first; from + count <= fn->slot_count; from += 1u)
    {
        const bool fit = eq_locals_fit(slots, from, locals, count);
        fits += fit ? 1u : 0u;
        for (uint32_t k = 0u; k < fn->slot_count && fit; k += 1u)
        {
            const uint32_t least = k - from < count ? locals[k - from].align : 1u;
            const uint32_t most = k - from < count ? locals[k - from].most : 1u;
            slots[k].align = fits == 1u || least < slots[k].align ? least : slots[k].align;
            slots[k].most = most > slots[k].most ? most : slots[k].most;
        }
    }
    for (uint32_t k = 0u; k < fn->slot_count; k += 1u)
    {
        EqSlot* const slot = &slots[k];
        const bool open = fits == 0u || slot->at >= 0;
        uint32_t least = 0u;
        uint32_t most = 0u;
        for (uint32_t i = 0u; i < fn->local_count && open; i += 1u)
        {
            const bool same = all[i].bytes == slot->bytes;
            least = same && (least == 0u || all[i].align < least) ? all[i].align : least;
            most = same && all[i].most > most ? all[i].most : most;
        }
        slot->align = !open ? slot->align : least != 0u ? least : 1u;
        slot->most = !open ? slot->most : most != 0u ? most : 1u;
    }
}

// Reads the report of where clang put each function's locals, which becomes F's own. The names of the kinds of slots have changed between clang's
// versions, so nothing goes by them but which slots are no locals. Without that, more of them could be one, and less gets proved.
static void eq_read_layout(EqFacts* f, char* layout)
{
    f->layout = layout;
    EqIrFunction* fn = NULL;
    for (const char* line = layout; line != NULL && *line != '\0';)
    {
        const char* const newline = strchr(line, '\n');
        const char* const end = newline != NULL ? newline : line + strlen(line);
        const char* const name = (const char*)memmem(line, (size_t)(end - line), "Function: ", 10u);
        if (name != NULL)
        {
            fn = eq_find_function(f, name + 10, (uint32_t)(end - name) - 10u);
            if (fn != NULL)
            {
                fn->slot_first = f->slots.count;
                fn->slot_count = 0u;
            }
        }
        else if (fn != NULL && strncmp(line, "Offset: [SP", 11u) == 0)
        {
            const char* const size = (const char*)memmem(line, (size_t)(end - line), "Size: ", 6u);
            const int64_t at = strtoll(line + 11, NULL, 10);
            const uint64_t bytes = size != NULL ? strtoull(size + 6, NULL, 10) : 0u;
            const bool spill = memmem(line, (size_t)(end - line), "Type: Spill", 11u) != NULL;
            EqSlot* const s = bytes != 0u ? (EqSlot*)wf_corpus_vec_add(&f->slots, 1u, sizeof(*s)) : NULL;
            if (s != NULL)
            {
                *s = (EqSlot){ .at = at, .bytes = bytes, .spill = spill };
                fn->slot_count += 1u;
            }
        }
        line = newline != NULL ? newline + 1 : NULL;
    }
    for (uint32_t i = 0u; i < f->functions.count; i += 1u)
    {
        const EqIrFunction* const one = &((const EqIrFunction*)f->functions.data)[i];
        if (one->slot_count != 0u)
        {
            eq_settle_slots(f, one);
        }
    }
}

static void eq_free_facts(EqFacts* f)
{
    free(f->ir);
    free(f->layout);
    free(f->functions.data);
    free(f->signatures.data);
    free(f->calls.data);
    free(f->divisions.data);
    free(f->slots.data);
    free(f->locals.data);
    free(f->nodes.data);
    free(f->types.data);
    free(f->objects.data);
    memset(f, 0, sizeof(*f));
}
