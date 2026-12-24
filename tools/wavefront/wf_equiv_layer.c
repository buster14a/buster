// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `wf_equiv layer` (#6249), which wf_equiv.c includes: a C file with one function for each operation of the engine's vector layer (host_isa.h,
// #6270). Built for Zen 5 the operation's name is the processor's instruction, and built for x86-64-v3 it is the layer's function. So a proof
// that both builds are equal says that the layer does what the instruction does, for every input.
//
// The operations come from the header itself: a line `#define _mm512_NAME buster_isa_NAME`, and the function's parameters. Vectors are passed
// through memory, since the two ABIs have them in different places, and an immediate has a function for each value that it can have.
//
// The list of --known, tests/wavefront/equiv/layer.tsv, has each operation by its name, what is proved of it, and for which immediates. What
// counts are the proofs themselves (eq_note_proof): each has the operation, the immediate and the masks in its name.
#pragma once

#define BUSTER_EQ_LAYER_PARAMETERS 64u
#define BUSTER_EQ_LAYER_NAMED 8u // of which so many are passed by themselves. More are the elements of a vector, which one pointer leads to
#define BUSTER_EQ_LAYER_TURNS 33u // one more than the lanes of the longest loop

// Operations that need an immediate, with how many values it has, or as many powers of two: all that clang accepts (eq_test_immediates).
// Those that the header has as a macro with arguments also have their result and parameters here.
typedef struct EqImmediate EqImmediate;
struct EqImmediate
{
    const char* name;
    uint32_t count;
    bool powers;
    const char* result;
    const char* parameters;
};

static const EqImmediate eq_immediates[] = {
    { "_mm512_ternarylogic_epi32", 256u, false, NULL, NULL },
    { "_mm512_ternarylogic_epi64", 256u, false, NULL, NULL },
    { "_mm512_shuffle_i32x4", 256u, false, NULL, NULL },
    { "_mm512_shuffle_i64x2", 256u, false, NULL, NULL },
    { "_mm512_alignr_epi32", 256u, false, NULL, NULL },
    { "_mm512_extracti32x4_epi32", 4u, false, NULL, NULL },
    { "_mm512_extracti64x4_epi64", 2u, false, NULL, NULL },
    { "_mm512_inserti64x4", 2u, false, NULL, NULL },
    { "_mm512_rol_epi32", 256u, false, NULL, NULL },
    { "_mm512_bslli_epi128", 256u, false, "__m512i", "__m512i a, int n" },
    { "_mm512_i32gather_epi32", 4u, true, "__m512i", "__m512i a, const void* p, int n" },
    { "_mm512_mask_i32gather_epi32", 4u, true, "__m512i", "__m512i a, __mmask16 k, __m512i b, const void* p, int n" },
    { "_mm512_mask_i32gather_epi64", 4u, true, "__m512i", "__m512i a, __mmask8 k, __m256i b, const void* p, int n" },
    { "_mm_cmp_sd_mask", 32u, false, "__mmask8", "__m128d a, __m128d b, int n" },
};

// The vectors' types, and how one gets from memory and back.
typedef struct EqVectorType EqVectorType;
struct EqVectorType
{
    const char* name;
    const char* load;
    const char* store;
};

static const EqVectorType eq_vector_types[] = {
    { "__m512i", "_mm512_loadu_si512(%s)", "_mm512_storeu_si512(o, " },
    { "__m256i", "_mm256_loadu_si256((const __m256i*)%s)", "_mm256_storeu_si256((__m256i*)o, " },
    { "__m128i", "_mm_loadu_si128((const __m128i*)%s)", "_mm_storeu_si128((__m128i*)o, " },
    { "__m128d", "_mm_loadu_pd((const double*)%s)", "_mm_storeu_pd((double*)o, " },
};

static const EqVectorType* eq_vector_type(const char* type)
{
    const EqVectorType* found = NULL;
    for (uint32_t i = 0u; i < sizeof(eq_vector_types) / sizeof(eq_vector_types[0]) && found == NULL; i += 1u)
    {
        found = strcmp(eq_vector_types[i].name, type) == 0 ? &eq_vector_types[i] : NULL;
    }
    return found;
}

// What is proved of an operation.
enum EqLayerClass
{
    EQ_LAYER_EVERY,
    EQ_LAYER_MASKS, // for those of enum EqMasks
    EQ_LAYER_OPEN,  // nothing, since its result isn't defined
    EQ_LAYER_CLASSES,
};

static const char* const eq_layer_classes[EQ_LAYER_CLASSES] = { "every input", "chosen masks", "no defined result" };

// An operation of the header with what is proved of it, or a line of the list.
typedef struct EqLayerLine EqLayerLine;
struct EqLayerLine
{
    char name[64];
    uint8_t class;
    uint8_t masks;      // of the proofs: a bit for each of enum EqMasks
    bool takes;         // an immediate
    uint64_t values[4]; // a bit for each immediate
};

typedef struct EqLayer EqLayer;
struct EqLayer
{
    char path[PATH_MAX];
    EqLayerLine* lines;
    uint32_t count;
    bool pending; // of the list: there is no layer yet
    bool failed;
};

// An operation: its name, and the types of its result and its parameters.
typedef struct EqOperation EqOperation;
struct EqOperation
{
    char name[64];
    char result[32];
    char types[BUSTER_EQ_LAYER_PARAMETERS][24];
    uint32_t count;
    const EqImmediate* immediate;
};

// Reads the parameters between AT and END. Each ends with its name. Returns false if there are too many, or more than 8 that aren't all of one
// type.
static bool eq_read_parameters(EqOperation* op, const char* at, const char* end)
{
    bool ok = true;
    while (at < end && ok)
    {
        const char* const comma = (const char*)memchr(at, ',', (size_t)(end - at));
        const char* stop = comma != NULL ? comma : end;
        const char* const next = comma != NULL ? comma + 1 : end;
        while (at < stop && (*at == ' ' || *at == '\n'))
        {
            at += 1;
        }
        while (stop > at && (stop[-1] == ' ' || stop[-1] == '\n'))
        {
            stop -= 1;
        }
        const char* last = stop; // where the name starts
        while (last > at && eq_is_word_byte(last[-1]))
        {
            last -= 1;
        }
        while (last > at && last[-1] == ' ')
        {
            last -= 1;
        }
        if (last > at)
        {
            ok = op->count < BUSTER_EQ_LAYER_PARAMETERS && (size_t)(last - at) < sizeof(op->types[0]);
            if (ok)
            {
                memcpy(op->types[op->count], at, (size_t)(last - at));
                op->types[op->count][last - at] = '\0';
                op->count += 1u;
            }
        }
        at = next;
    }
    for (uint32_t i = 1u; i < op->count && op->count > BUSTER_EQ_LAYER_NAMED; i += 1u)
    {
        ok = ok && strcmp(op->types[i], op->types[0]) == 0;
    }
    return ok;
}

// Finds the layer's function FUNCTION in TEXT, for its result and parameters.
static bool eq_find_layer_function(const char* text, const char* function, EqOperation* op)
{
    static const char mark[] = "BUSTER_ISA_INLINE ";
    const size_t length = strlen(function);
    bool found = false;
    for (const char* at = strstr(text, mark); at != NULL && !found; at = strstr(at, mark))
    {
        at += sizeof(mark) - 1u;
        const char* const open = strchr(at, '(');
        const char* const close = open != NULL ? strchr(open, ')') : NULL;
        if (close != NULL && (size_t)(open - at) > length && memcmp(open - length, function, length) == 0 && open[-(ptrdiff_t)length - 1] == ' ')
        {
            const size_t result = (size_t)(open - at) - length - 1u;
            found = result < sizeof(op->result) && eq_read_parameters(op, open + 1, close);
            snprintf(op->result, sizeof(op->result), "%.*s", (int)result, at);
        }
    }
    return found;
}

// How many lanes the mask of OP's access to memory has, or 0 if it has none. MASK gets the mask's number among the parameters.
static uint32_t eq_masked_lanes(const EqOperation* op, uint32_t* mask)
{
    bool memory = false;
    uint32_t lanes = 0u;
    *mask = op->count;
    for (uint32_t i = 0u; i < op->count; i += 1u)
    {
        const bool here = strncmp(op->types[i], "__mmask", 7u) == 0;
        memory = memory || strchr(op->types[i], '*') != NULL;
        *mask = here ? i : *mask;
        lanes = here ? (uint32_t)strtoul(op->types[i] + 7, NULL, 10) : lanes;
    }
    return memory ? lanes : 0u;
}

// Which masks a function is for: all, or any lower or upper half beside an empty or a full other one, or those that repeat 16 bits. A loop
// over the bits of both halves would have too many paths, so a mistake that only shows if both are partly set isn't found.
enum EqMasks
{
    EQ_ALL_MASKS,
    EQ_LOW_AND_NONE,
    EQ_LOW_AND_ALL,
    EQ_HIGH_AND_NONE,
    EQ_HIGH_AND_ALL,
    EQ_REPEATED,
};

static const char* const eq_mask_suffixes[] = { "", "_low", "_low_and_all", "_high", "_high_and_all", "_repeated" }; // in the functions' names

// Writes the function for OP with the immediate VALUE, if it has one, and MASKS.
static void eq_write_operation(FILE* out, const EqOperation* op, uint32_t value, enum EqMasks masks)
{
    const EqVectorType* const result = eq_vector_type(op->result);
    const bool nothing = strcmp(op->result, "void") == 0;
    const bool many = op->count > BUSTER_EQ_LAYER_NAMED;
    const bool aligned = strstr(op->name, "_load_") != NULL || strstr(op->name, "_store_") != NULL;
    // Of a cast to a longer vector only the lower part is defined.
    const bool wider = strstr(op->name, "_cast") != NULL && op->count == 1u && result == &eq_vector_types[0] && strcmp(op->types[0], op->result) != 0;
    const uint32_t shown = op->immediate != NULL ? op->count - 1u : op->count;
    uint32_t mask = 0u;
    const uint32_t lanes = eq_masked_lanes(op, &mask);
    fprintf(out, "%s layer%s%s", result != NULL || nothing ? "void" : "uint64_t", op->name, eq_mask_suffixes[masks]);
    if (op->immediate != NULL)
    {
        fprintf(out, "_%u", value);
    }
    fprintf(out, "(%s", result != NULL ? "unsigned char* o" : "");
    for (uint32_t i = 0u; i < (many ? 1u : shown); i += 1u)
    {
        const char* const type = op->types[i];
        fprintf(out, "%s", i != 0u || result != NULL ? ", " : "");
        if (many || eq_vector_type(type) != NULL)
        {
            fprintf(out, "const %s* %c", many ? type : "unsigned char", 'a' + (int)i);
        }
        else if (masks != EQ_ALL_MASKS && i == mask)
        {
            fprintf(out, "__mmask%u %c", masks == EQ_REPEATED ? 16u : lanes / 2u, 'a' + (int)i);
        }
        else
        {
            fprintf(out, "%s %c", type, 'a' + (int)i);
        }
    }
    fprintf(out, "%s) { %s", shown == 0u && result == NULL ? "void" : "", result != NULL || nothing ? "" : "return (uint64_t)");
    if (result != NULL)
    {
        const bool half_vector = wider && strcmp(op->types[0], "__m256i") == 0;
        fprintf(out, "%s%s", wider ? eq_vector_types[half_vector ? 1u : 2u].store : result->store, wider ? half_vector ? "_mm512_castsi512_si256(" : "_mm512_castsi512_si128(" : "");
    }
    fprintf(out, "%s(", op->name);
    for (uint32_t i = 0u; i < op->count; i += 1u)
    {
        const char* const type = op->types[i];
        const EqVectorType* const vector = eq_vector_type(type);
        const char name[2] = { (char)('a' + (int)(many ? 0u : i)), '\0' };
        fprintf(out, "%s", i != 0u ? ", " : "");
        if (many)
        {
            fprintf(out, "a[%u]", i);
        }
        else if (i == shown)
        {
            fprintf(out, "%u", value);
        }
        else if (vector != NULL)
        {
            fprintf(out, vector->load, name);
        }
        else if (strchr(type, '*') != NULL && aligned)
        {
            fprintf(out, "(%s)((uintptr_t)%s & ~(uintptr_t)63)", type, name);
        }
        else if (masks == EQ_REPEATED && i == mask)
        {
            fprintf(out, "(%s)(%s * %s)", type, name, lanes == 64u ? "0x0001000100010001ull" : "0x00010001u");
        }
        else if (masks != EQ_ALL_MASKS && i == mask)
        {
            const bool high = masks == EQ_HIGH_AND_NONE || masks == EQ_HIGH_AND_ALL;
            const char* const rest = masks == EQ_LOW_AND_ALL ? "~(%s)0 << %u" : masks == EQ_HIGH_AND_ALL ? "~(%s)0 >> %u" : "(%s)0 >> %u";
            fprintf(out, "(%s)((%s)%s << %u | ", type, type, name, high ? lanes / 2u : 0u);
            fprintf(out, rest, type, lanes / 2u);
            fprintf(out, ")");
        }
        else
        {
            fprintf(out, "%s", name);
        }
    }
    fprintf(out, ")%s%s; }\n", wider ? ")" : "", result != NULL ? ")" : "");
}

static EqLayerLine* eq_find_layer_line(const EqLayer* layer, const char* name)
{
    EqLayerLine* found = NULL;
    for (uint32_t i = 0u; i < layer->count && found == NULL; i += 1u)
    {
        found = strcmp(layer->lines[i].name, name) == 0 ? &layer->lines[i] : NULL;
    }
    return found;
}

// Adds a line for NAME. Returns NULL with a message if there is one already.
static EqLayerLine* eq_add_layer_line(EqLayer* layer, const char* name)
{
    EqLayerLine* added = NULL;
    if (eq_find_layer_line(layer, name) != NULL)
    {
        fprintf(stderr, "wf_equiv: %s has %s twice\n", layer->path, name);
    }
    else
    {
        if (layer->count % 64u == 0u)
        {
            EqLayerLine* const more = (EqLayerLine*)realloc(layer->lines, (layer->count + 64u) * sizeof(EqLayerLine));
            layer->failed = more == NULL;
            layer->lines = more != NULL ? more : layer->lines;
        }
        if (!layer->failed)
        {
            added = &layer->lines[layer->count];
            memset(added, 0, sizeof(*added));
            snprintf(added->name, sizeof(added->name), "%s", name);
            layer->count += 1u;
        }
    }
    layer->failed = layer->failed || added == NULL;
    return added;
}

// The immediates of OF, a bit for each.
static void eq_immediate_values(const EqImmediate* of, uint64_t values[4])
{
    memset(values, 0, 4u * sizeof(values[0]));
    for (uint32_t i = 0u; of != NULL && i < of->count; i += 1u)
    {
        const uint32_t value = of->powers ? 1u << i : i;
        values[value / 64u] |= UINT64_C(1) << (value % 64u);
    }
}

// Reads a set of immediates, such as 0-255 or 1,2,4,8, or - for an operation that takes none. Returns false if it isn't one or has a value twice.
static bool eq_read_values(const char* text, size_t length, EqLayerLine* line)
{
    const char* const end = text + length;
    line->takes = length != 1u || text[0] != '-';
    bool ok = length != 0u;
    for (const char* at = text; line->takes && ok && at < end;)
    {
        char* next = NULL;
        const unsigned long first = strtoul(at, &next, 10);
        ok = next != at && next <= end;
        const bool range = ok && next < end && *next == '-';
        const char* const upper = next + (range ? 1 : 0);
        const unsigned long last = range ? strtoul(upper, &next, 10) : first;
        ok = ok && next <= end && (!range || next != upper) && first <= last && last < 256u && (next == end || (*next == ',' && next + 1 < end));
        for (unsigned long v = first; ok && v <= last; v += 1u)
        {
            ok = (line->values[v / 64u] >> (v % 64u) & 1u) == 0u;
            line->values[v / 64u] |= UINT64_C(1) << (v % 64u);
        }
        at = next + 1;
    }
    return ok;
}

// The same as text.
static const char* eq_values_text(const EqLayerLine* line, char out[1024])
{
    size_t length = 0u;
    snprintf(out, 1024u, "%s", line->takes ? "" : "-");
    for (uint32_t v = 0u; v < 256u && line->takes && length < 1000u; v += 1u)
    {
        uint32_t last = v;
        while (last < 256u && (line->values[last / 64u] >> (last % 64u) & 1u) != 0u)
        {
            last += 1u;
        }
        if (last > v)
        {
            length += (size_t)snprintf(out + length, 1024u - length, last - v > 2u ? "%s%u-%u" : "%s%u", length != 0u ? "," : "", v, last - 1u);
            last = last - v == 2u ? v + 1u : last;
        }
        v = last > v ? last - 1u : v;
    }
    return out;
}

// Reads the list at PATH: NAME, a class and the immediates, with a tab between them, and at most one line `pending`, a tab and an issue. Returns
// false with a message if a line isn't one.
static bool eq_read_layer_list(const char* path, EqLayer* list)
{
    char** lines = NULL;
    const uint32_t count = eq_read_lines(path, &lines);
    memset(list, 0, sizeof(*list));
    snprintf(list->path, sizeof(list->path), "%s", path);
    for (uint32_t i = 0u; i < count && !list->failed; i += 1u)
    {
        const char* const name = lines[i];
        const size_t name_length = strcspn(name, "\t");
        const char* const class = name + name_length + (name[name_length] != '\0' ? 1u : 0u);
        const size_t class_length = strcspn(class, "\t");
        const char* const values = class + class_length + (class[class_length] != '\0' ? 1u : 0u);
        if (eq_same_text(name, name_length, "pending", 7u))
        {
            list->failed = list->pending || class[0] != '#' || class[strspn(class + 1, "0123456789") + 1u] != '\0' || class[1] == '\0';
            list->pending = true;
        }
        else
        {
            char text[64];
            uint8_t which = 0u;
            snprintf(text, sizeof(text), "%.*s", (int)name_length, name);
            while (which < EQ_LAYER_CLASSES && !eq_same_text(class, class_length, eq_layer_classes[which], strlen(eq_layer_classes[which])))
            {
                which += 1u;
            }
            EqLayerLine* const line = name_length < sizeof(text) ? eq_add_layer_line(list, text) : NULL;
            const bool ok = line != NULL && which < EQ_LAYER_CLASSES && eq_read_values(values, strlen(values), line);
            if (line != NULL)
            {
                line->class = which;
            }
            list->failed = list->failed || !ok;
        }
        if (list->failed)
        {
            fprintf(stderr, "wf_equiv: %s: not NAME, %s, %s or %s, and - or the immediates, each once, or `pending` and an issue: %s\n", path, eq_layer_classes[0], eq_layer_classes[1], eq_layer_classes[2], name);
        }
    }
    free(lines);
    return !list->failed;
}

enum EqLayerState
{
    EQ_LAYER_NONE,
    EQ_LAYER_THERE,
    EQ_LAYER_BROKEN,
};

// Writes the functions for all operations of the header at PATH to OUT, and the operations to LAYER. Has a message if one isn't understood, if one
// is there twice, or if the header has only one of the layer's macro and its operations. A name that the header takes away from clang with #undef
// must be an operation, too, so that none can stay unseen because it is defined in another way.
static enum EqLayerState eq_write_layer(FILE* out, const char* path, EqLayer* layer)
{
    static const char define[] = "\n#define ";
    static const char undef[] = "\n#undef _";
    static const char macro[] = "BUSTER_HOST_ISA_V3";
    char* const text = eq_read_text(path);
    bool ok = text != NULL;
    bool marked = false;
    memset(layer, 0, sizeof(*layer));
    snprintf(layer->path, sizeof(layer->path), "%s", path);
    fprintf(out, "#include \"%s\"\n#include <stdint.h>\n#pragma clang diagnostic ignored \"-Wpsabi\"\n", path);
    for (const char* at = ok ? strstr(text, define) : NULL; at != NULL && ok; at = strstr(at, define))
    {
        at += sizeof(define) - 1u;
        const size_t length = strcspn(at, " (\n");
        const bool takes = at[length] == '(';
        const char* const to = at + length + (at[length] != '\0' ? 1u : 0u);
        const bool renames = !takes && strncmp(to, "buster_isa_", 11u) == 0;
        marked = marked || eq_same_text(at, length, macro, sizeof(macro) - 1u);
        if (strncmp(at, "_mm", 3u) == 0 || (at[0] == '_' && renames))
        {
            EqOperation op = { 0 };
            snprintf(op.name, sizeof(op.name), "%.*s", (int)length, at);
            for (uint32_t i = 0u; i < sizeof(eq_immediates) / sizeof(eq_immediates[0]); i += 1u)
            {
                op.immediate = strcmp(eq_immediates[i].name, op.name) == 0 ? &eq_immediates[i] : op.immediate;
            }
            const char* const parameters = op.immediate != NULL ? op.immediate->parameters : NULL;
            char function[96];
            snprintf(function, sizeof(function), "%.*s", (int)strcspn(to, " \n"), to);
            if (length >= sizeof(op.name))
            {
                ok = false;
            }
            else if (parameters != NULL)
            {
                snprintf(op.result, sizeof(op.result), "%s", op.immediate->result);
                ok = takes && eq_read_parameters(&op, parameters, parameters + strlen(parameters));
            }
            else
            {
                ok = renames && eq_find_layer_function(text, function, &op);
            }
            uint32_t mask = 0u;
            const uint32_t lanes = eq_masked_lanes(&op, &mask);
            const bool split = lanes > (strcmp(op.result, "void") == 0 ? 16u : 32u); // what a function may take, by trial
            ok = ok && (!split || op.immediate == NULL);
            if (!ok)
            {
                fprintf(stderr, "wf_equiv: %s: %s isn't understood: see wf_equiv_layer.c\n", path, op.name);
            }
            EqLayerLine* const line = ok ? eq_add_layer_line(layer, op.name) : NULL;
            ok = line != NULL;
            if (ok)
            {
                const bool defined = strstr(op.name, "_undefined_") == NULL; // or any result would do
                line->class = !defined ? EQ_LAYER_OPEN : split ? EQ_LAYER_MASKS : EQ_LAYER_EVERY;
                line->takes = op.immediate != NULL;
                for (uint32_t value = 0u; value < (op.immediate != NULL ? op.immediate->count : 1u) && defined; value += 1u)
                {
                    for (uint32_t masks = split ? EQ_LOW_AND_NONE : EQ_ALL_MASKS; masks <= (split ? EQ_REPEATED : EQ_ALL_MASKS); masks += 1u)
                    {
                        eq_write_operation(out, &op, op.immediate != NULL && op.immediate->powers ? 1u << value : value, (enum EqMasks)masks);
                    }
                }
            }
        }
    }
    for (const char* at = ok ? strstr(text, undef) : NULL; at != NULL && ok; at = strstr(at, undef))
    {
        char name[64];
        at += sizeof(undef) - 2u;
        snprintf(name, sizeof(name), "%.*s", (int)strcspn(at, " \n"), at);
        ok = eq_find_layer_line(layer, name) != NULL;
        if (!ok)
        {
            fprintf(stderr, "wf_equiv: %s takes %s away from clang, and has no operation of that name in a form that is understood: see wf_equiv_layer.c\n", path, name);
        }
    }
    if (ok && marked != (layer->count != 0u))
    {
        fprintf(stderr, marked ? "wf_equiv: %s has the vector layer's macro %s and none of its operations\n" : "wf_equiv: %s has operations of a vector layer and not its macro %s\n", path, macro);
        ok = false;
    }
    free(text);
    return !ok ? EQ_LAYER_BROKEN : marked ? EQ_LAYER_THERE : EQ_LAYER_NONE;
}

// Notes that the function NAME is proved, for the operation, the immediate and the masks in it. Returns false if they aren't one of LAYER's, or if
// that was proved already.
static bool eq_note_proof(EqLayer* layer, const char* name)
{
    bool noted = false;
    for (uint32_t i = 0u; i < layer->count && !noted; i += 1u)
    {
        EqLayerLine* const line = &layer->lines[i];
        const size_t length = strlen(line->name);
        if (strncmp(name, "layer", 5u) == 0 && strncmp(name + 5, line->name, length) == 0)
        {
            const char* const rest = name + 5u + length;
            const size_t digits = rest[0] == '_' ? strspn(rest + 1, "0123456789") : 0u;
            const unsigned long value = digits != 0u && digits < 4u ? strtoul(rest + 1, NULL, 10) : 256u;
            if (line->takes && value < 256u && rest[digits + 1u] == '\0')
            {
                noted = (line->values[value / 64u] >> (value % 64u) & 1u) == 0u;
                line->values[value / 64u] |= UINT64_C(1) << (value % 64u);
                line->masks |= noted ? 1u << EQ_ALL_MASKS : 0u;
            }
            for (uint32_t m = line->class == EQ_LAYER_MASKS ? EQ_LOW_AND_NONE : EQ_ALL_MASKS; m <= (line->class == EQ_LAYER_MASKS ? EQ_REPEATED : EQ_ALL_MASKS) && !line->takes; m += 1u)
            {
                if (strcmp(rest, eq_mask_suffixes[m]) == 0)
                {
                    noted = (line->masks >> m & 1u) == 0u;
                    line->masks |= (uint8_t)(1u << m);
                }
            }
        }
    }
    return noted;
}

// Whether the proofs that LINE has are all that its class says: for each immediate, or for each kind of masks.
static bool eq_is_covered(const EqLayerLine* line)
{
    uint64_t values[4] = { 0u };
    for (uint32_t i = 0u; i < sizeof(eq_immediates) / sizeof(eq_immediates[0]) && line->takes; i += 1u)
    {
        if (strcmp(eq_immediates[i].name, line->name) == 0)
        {
            eq_immediate_values(&eq_immediates[i], values);
        }
    }
    const uint8_t masks = line->class == EQ_LAYER_MASKS ? (1u << (EQ_REPEATED + 1u)) - (1u << EQ_LOW_AND_NONE) : line->class == EQ_LAYER_EVERY ? 1u << EQ_ALL_MASKS : 0u;
    return line->masks == masks && (line->class == EQ_LAYER_OPEN || memcmp(line->values, values, sizeof(values)) == 0);
}

// Compares what is proved of LAYER with LIST, if there is one, and says how much that is. Returns how many operations are wrong.
static uint32_t eq_check_layer(const EqLayer* layer, const EqLayer* list)
{
    uint32_t wrong = 0u;
    uint32_t totals[EQ_LAYER_CLASSES] = { 0u };
    char have[1024];
    char want[1024];
    for (uint32_t i = 0u; i < layer->count; i += 1u)
    {
        const EqLayerLine* const line = &layer->lines[i];
        const EqLayerLine* const known = list != NULL ? eq_find_layer_line(list, line->name) : line;
        const bool covered = eq_is_covered(line);
        const bool same = known != NULL && known->class == line->class && known->takes == line->takes && memcmp(known->values, line->values, sizeof(line->values)) == 0;
        if (!covered)
        {
            printf("%s: not all of it is proved: immediates %s\n", line->name, eq_values_text(line, have));
        }
        else if (known == NULL)
        {
            printf("%s isn't in %s, which needs the line: %s\t%s\t%s\n", line->name, list->path, line->name, eq_layer_classes[line->class], eq_values_text(line, have));
        }
        else if (!same)
        {
            printf("%s has `%s` and the immediates %s, and in %s `%s` and %s\n", line->name, eq_layer_classes[line->class], eq_values_text(line, have), list->path, eq_layer_classes[known->class],
                   eq_values_text(known, want));
        }
        wrong += covered && same ? 0u : 1u;
        totals[line->class] += covered && same ? 1u : 0u;
    }
    for (uint32_t i = 0u; list != NULL && i < list->count; i += 1u)
    {
        if (eq_find_layer_line(layer, list->lines[i].name) == NULL)
        {
            printf("%s is in %s, and %s doesn't have it\n", list->lines[i].name, list->path, layer->path);
            wrong += 1u;
        }
    }
    printf("vector layer: %u operations, %u proved for every input, %u for chosen masks, %u without a defined result%s\n", layer->count, totals[EQ_LAYER_EVERY], totals[EQ_LAYER_MASKS],
           totals[EQ_LAYER_OPEN], wrong != 0u ? ", and the rest is wrong" : list != NULL ? ", as the list has them" : "");
    return wrong;
}
