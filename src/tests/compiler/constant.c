// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The tests of constant values (#6202, C1): compiler/constant.c by itself, on compiler/number.c, which tests/compiler/number.c tests. Part
// of tests/compiler/opt/opt.c, which includes the engine. Their inputs are in src/samples/compiler/constants:
//   operators.tsv  a checksum of clang's results for each operator, left type and right type, over all pairs of the values that
//                  wf_ct_values has for the two types. `--const-refresh` writes it, and `--const-row` prints the values behind one.
//   forms.tsv      the forms that decide what an integer constant expression is, with the answers of the design
//                  (docs/c-types-and-constants.md, "Three facts about a constant") and of clang and gcc.
//   wf_opt_test --const DIR                         both tables, and addresses
//   wf_opt_test --const-random CLANG COUNT SEED     random expressions, whose value and facts clang is asked for
//   wf_opt_test --const-refresh CLANG DIR           clang's answers again; about a minute
//   wf_opt_test --const-row CLANG OP LEFT RIGHT     one cell of operators.tsv: each pair, clang's bytes and the engine's
#include <limits.h>

static WfEngine ct_eng;
static WfOptCtx ct_opt;

static bool wf_ct_start(void)
{
    WfOptCfg cfg = {
        .opt_active = true,
        .opt_level = WF_OPT_O2,
        .arch = WF_OPT_ARCH_X86_64,
        .fp_contract = WF_OPT_FP_CONTRACT_ON,
    };
    const bool ok = wf_engine_init_ex(&ct_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) && wf_opt_init_cold(&ct_eng, &ct_opt, &cfg);
    if (!ok)
    {
        fprintf(stderr, "FAIL [const]: no engine\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 1. Types, their values, and an operator's results as bytes
// ---------------------------------------------------------------------------

#define BUSTER_WF_CT_INTS 14u
#define BUSTER_WF_CT_REALS 4u
#define BUSTER_WF_CT_TYPES 21u
#define BUSTER_WF_CT_VALUES 12u

static const char* const ct_names[BUSTER_WF_CT_TYPES] = {
    "_Bool", "char", "signed char", "unsigned char", "short", "unsigned short", "int", "unsigned int", "long", "unsigned long",
    "long long", "unsigned long long", "__int128", "unsigned __int128", "float", "double", "long double", "__float128",
    "_Complex float", "_Complex double", "_Complex long double",
};

// A value of a type: as clang reads it, and as the engine has it.
typedef struct WfCtValue WfCtValue;
struct WfCtValue
{
    char text[200];
    WfConst c;
};

static WfType wf_ct_type(uint32_t index)
{
    static const uint8_t ranks[BUSTER_WF_CT_INTS] = {
        WF_RANK_BOOL, WF_RANK_CHAR, WF_RANK_CHAR, WF_RANK_CHAR, WF_RANK_SHORT, WF_RANK_SHORT, WF_RANK_INT, WF_RANK_INT,
        WF_RANK_LONG, WF_RANK_LONG, WF_RANK_LONG_LONG, WF_RANK_LONG_LONG, WF_RANK_INT128, WF_RANK_INT128,
    };
    static const uint32_t reals[BUSTER_WF_CT_REALS] = {
        2u | BUSTER_WF_TY_FLOAT,
        3u | BUSTER_WF_TY_FLOAT,
        1u | BUSTER_WF_TY_FLOAT,
        1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT,
    };
    WfType type;
    if (index < BUSTER_WF_CT_INTS)
    {
        type = wf_type_int((WfRank)ranks[index], index >= 3u && index % 2u == 1u);
        type.code |= index == 2u ? BUSTER_WF_TYPE_MARK : 0u; // `signed char`, which has plain `char`'s word
    }
    else if (index < BUSTER_WF_CT_INTS + BUSTER_WF_CT_REALS)
    {
        type = wf_type_of_word(reals[index - BUSTER_WF_CT_INTS]);
    }
    else
    {
        type = wf_type_of_word(wf_make_complex_type_cold(&ct_eng, reals[index - BUSTER_WF_CT_INTS - BUSTER_WF_CT_REALS]));
    }
    return type;
}

static inline bool wf_ct_is_int(uint32_t index)
{
    return index < BUSTER_WF_CT_INTS;
}

static inline bool wf_ct_is_complex(uint32_t index)
{
    return index >= BUSTER_WF_CT_INTS + BUSTER_WF_CT_REALS;
}

// The floating values, format by format: zeros, plain numbers, the largest one, the least, infinity and two NaNs.
#define BUSTER_WF_CT_REAL_VALUES 11u
static void wf_ct_real(uint32_t format, uint32_t index, char* text, size_t size, WfReal* value)
{
    static const char* const numbers[] = { "0.0", "-0.0", "1.5", "-2.25", "0.1", "3e9" };
    static const char* const largest[] = { "0x1.fffffep127", "0x1.fffffffffffffp1023", "0x1.fffffffffffffffep16383", "0x1.ffffffffffffffffffffffffffffp16383" };
    static const char* const least[] = { "0x1p-149", "0x1p-1074", "0x1p-16445", "0x1p-16494" };
    static const char* const suffixes[] = { "f", "", "l", "q" };
    static const char* const builtins[] = { "f", "", "l", "f128" };
    const WfRealFormat f = (WfRealFormat)format;
    const WfReal nan = wf_real_constant(f, WF_SOFT_NAN, false);
    if (index < 8u)
    {
        const char* const number = index < 6u ? numbers[index] : (index == 6u ? largest[format] : least[format]);
        const char* end = NULL;
        // A literal has no sign.
        const bool negative = number[0] == '-';
        *value = wf_real_parse(f, number + (negative ? 1 : 0), &end);
        *value = negative ? wf_real_negate(f, *value) : *value;
        snprintf(text, size, "%s%s", number, suffixes[format]);
    }
    else if (index == 8u)
    {
        *value = wf_real_constant(f, WF_SOFT_INFINITE, false);
        snprintf(text, size, "__builtin_inf%s()", builtins[format]);
    }
    else
    {
        *value = index == 9u ? wf_real_from_bits(f, wf_real_bits(f, nan) | 0x12u) : wf_real_negate(f, nan);
        snprintf(text, size, index == 9u ? "__builtin_nan%s(\"0x12\")" : "-__builtin_nan%s(\"\")", builtins[format]);
    }
}

// The values of a type; returns how many.
static uint32_t wf_ct_values(uint32_t index, WfCtValue* values)
{
    const WfType type = wf_ct_type(index);
    uint32_t count = 0u;
    if (wf_ct_is_int(index))
    {
        const uint32_t bits = wf_type_int_bits(type);
        const bool is_unsigned = wf_type_int_unsigned(type);
        const __int128 top = (__int128)((unsigned __int128)1 << (bits - 1u));
        const __int128 numbers[] = { 0, 1, -1, is_unsigned ? 0 : top, is_unsigned ? -1 : (__int128)((unsigned __int128)top - 1u), 6, 33 };
        for (count = 0u; count < sizeof(numbers) / sizeof(numbers[0]); count += 1u)
        {
            const unsigned __int128 u = (unsigned __int128)numbers[count];
            snprintf(values[count].text, sizeof(values[count].text), "((%s)(((unsigned __int128)0x%llxu << 64) | 0x%llxu))", ct_names[index],
                     (unsigned long long)(u >> 64), (unsigned long long)u);
            values[count].c = wf_const_integer(numbers[count], type);
        }
    }
    else if (!wf_ct_is_complex(index))
    {
        for (count = 0u; count < BUSTER_WF_CT_REAL_VALUES; count += 1u)
        {
            WfReal value;
            char text[100];
            wf_ct_real(index - BUSTER_WF_CT_INTS, count, text, sizeof(text), &value);
            snprintf(values[count].text, sizeof(values[count].text), "(%s)", text);
            values[count].c = wf_const_real(value, type, false);
        }
    }
    else
    {
        static const uint8_t parts[][2] = { { 0u, 0u }, { 2u, 3u }, { 1u, 2u }, { 4u, 6u }, { 7u, 2u }, { 8u, 9u }, { 3u, 8u }, { 9u, 2u }, { 9u, 8u } };
        for (count = 0u; count < sizeof(parts) / sizeof(parts[0]); count += 1u)
        {
            const uint32_t format = index - BUSTER_WF_CT_INTS - BUSTER_WF_CT_REALS;
            char re[80], im[80];
            WfReal value[2];
            wf_ct_real(format, parts[count][0], re, sizeof(re), &value[0]);
            wf_ct_real(format, parts[count][1], im, sizeof(im), &value[1]);
            snprintf(values[count].text, sizeof(values[count].text), "__builtin_complex(%s, %s)", re, im);
            values[count].c = wf_const_real(value[0], type, false);
            values[count].c.real.im = value[1];
        }
    }
    return count;
}

// The operators of the table. A row of a binary one has a cell for each right type, and one of a prefix operator a single cell.
typedef struct WfCtOp WfCtOp;
struct WfCtOp
{
    const char* name;
    uint8_t token;
    uint8_t form; // WF_CT_*
};
enum
{
    WF_CT_BINARY,
    WF_CT_PREFIX,
    WF_CT_CAST,   // `(RIGHT)left`
    WF_CT_SELECT, // `c ? left : right`, with 1 and 0 for c by turns
};
#define BUSTER_WF_CT_OPS 26u
static const WfCtOp ct_ops[BUSTER_WF_CT_OPS] = {
    { "||", WF_TOK_LOR, WF_CT_BINARY },
    { "&&", WF_TOK_LAND, WF_CT_BINARY },
    { "|", WF_TOK_BITOR, WF_CT_BINARY },
    { "^", WF_TOK_BITXOR, WF_CT_BINARY },
    { "&", WF_TOK_AMP, WF_CT_BINARY },
    { "==", WF_TOK_EQ, WF_CT_BINARY },
    { "!=", WF_TOK_NE, WF_CT_BINARY },
    { "<", WF_TOK_LT, WF_CT_BINARY },
    { "<=", WF_TOK_LE, WF_CT_BINARY },
    { ">", WF_TOK_GT, WF_CT_BINARY },
    { ">=", WF_TOK_GE, WF_CT_BINARY },
    { "<<", WF_TOK_SHL, WF_CT_BINARY },
    { ">>", WF_TOK_SHR, WF_CT_BINARY },
    { "+", WF_TOK_PLUS, WF_CT_BINARY },
    { "-", WF_TOK_MINUS, WF_CT_BINARY },
    { "*", WF_TOK_STAR, WF_CT_BINARY },
    { "/", WF_TOK_SLASH, WF_CT_BINARY },
    { "%", WF_TOK_PERCENT, WF_CT_BINARY },
    { "+x", WF_TOK_PLUS, WF_CT_PREFIX },
    { "-x", WF_TOK_MINUS, WF_CT_PREFIX },
    { "~x", WF_TOK_BITNOT, WF_CT_PREFIX },
    { "!x", WF_TOK_LNOT, WF_CT_PREFIX },
    { "__real__", WF_TOK_KW_REAL, WF_CT_PREFIX },
    { "__imag__", WF_TOK_KW_IMAG, WF_CT_PREFIX },
    { "cast", 0u, WF_CT_CAST },
    { "?:", 0u, WF_CT_SELECT },
};

// Whether C, or GNU C for complex values, has the operator on the two types. Complex binary128 isn't supported (#5600).
static bool wf_ct_valid(const WfCtOp* op, uint32_t left, uint32_t right)
{
    const bool ints = wf_ct_is_int(left) && wf_ct_is_int(right);
    const bool complex = wf_ct_is_complex(left) || wf_ct_is_complex(right);
    const bool binary128 = left == BUSTER_WF_CT_TYPES - 4u || right == BUSTER_WF_CT_TYPES - 4u;
    bool valid = !(complex && binary128) || op->token == WF_TOK_LAND || op->token == WF_TOK_LOR;
    if (op->form == WF_CT_PREFIX)
    {
        valid = right == 0u && (op->token != WF_TOK_BITNOT || ints || wf_ct_is_complex(left));
    }
    else if (op->form == WF_CT_CAST)
    {
        valid = true;
    }
    else if (op->token >= WF_TOK_LT && op->token <= WF_TOK_GE)
    {
        valid = !complex;
    }
    else if (op->token == WF_TOK_BITOR || op->token == WF_TOK_BITXOR || op->token == WF_TOK_AMP || op->token == WF_TOK_SHL || op->token == WF_TOK_SHR || op->token == WF_TOK_PERCENT)
    {
        valid = ints;
    }
    return valid;
}

static WfConst wf_ct_apply(const WfCtOp* op, const WfConst* a, const WfConst* b, uint32_t right, uint32_t turn)
{
    WfConst r;
    switch (op->form)
    {
        case WF_CT_PREFIX: r = wf_const_unary(&ct_eng, op->token, *a); break;
        case WF_CT_CAST: r = wf_const_cast(&ct_eng, *a, wf_ct_type(right)); break;
        case WF_CT_SELECT: r = wf_const_select(&ct_eng, wf_const_truth_value(turn % 2u == 0u), *a, *b, false); break;
        default: r = wf_const_binary(&ct_eng, op->token, *a, *b); break;
    }
    return r;
}

// The expression of one pair as clang reads it.
static void wf_ct_text(const WfCtOp* op, const char* a, const char* b, uint32_t right, uint32_t turn, char* text, size_t size)
{
    switch (op->form)
    {
        case WF_CT_PREFIX: snprintf(text, size, "(%.*s %s)", op->name[1] == 'x' ? 1 : 8, op->name, a); break;
        case WF_CT_CAST: snprintf(text, size, "((%s)%s)", ct_names[right], a); break;
        case WF_CT_SELECT: snprintf(text, size, "(%u ? %s : %s)", turn % 2u == 0u ? 1u : 0u, a, b); break;
        default: snprintf(text, size, "(%s %s %s)", a, op->name, b); break;
    }
}

// Whether the pair has no value: an integer division by zero.
static bool wf_ct_by_zero(const WfCtOp* op, const WfConst* a, const WfConst* b)
{
    return op->form == WF_CT_BINARY && (op->token == WF_TOK_SLASH || op->token == WF_TOK_PERCENT) && a->kind == WF_CONST_INT && b->kind == WF_CONST_INT && b->integer == 0;
}

// The bytes of an object that has the value; returns how many.
static uint32_t wf_ct_bytes(const WfConst* c, uint8_t* bytes)
{
    uint32_t size = 0u;
    if (c->kind == WF_CONST_INT)
    {
        size = (wf_type_int_bits(c->type) + 7u) / 8u;
        memcpy(bytes, &c->integer, size);
    }
    else if (c->kind == WF_CONST_FLOAT)
    {
        const WfRealFormat format = wf_type_real_format(wf_type_real_part(&ct_eng, c->type));
        size = format == WF_REAL_F32 ? 4u : (format == WF_REAL_F64 ? 8u : 16u);
        wf_real_store(format, c->real.re, bytes);
        if (wf_ty_is_complex(&ct_eng, c->type.word))
        {
            wf_real_store(format, c->real.im, bytes + size);
            size *= 2u;
        }
    }
    return size;
}

static uint32_t wf_ct_hash(uint32_t hash, const uint8_t* bytes, uint32_t size)
{
    for (uint32_t i = 0u; i < size; i += 1u)
    {
        hash = (hash ^ bytes[i]) * UINT32_C(16777619);
    }
    return hash;
}

// The type's number, BUSTER_WF_CT_TYPES for one that isn't in the table.
static uint32_t wf_ct_index(WfType type)
{
    uint32_t index = 0u;
    while (index < BUSTER_WF_CT_TYPES && (wf_ct_type(index).word != type.word || wf_ct_type(index).code != type.code))
    {
        index += 1u;
    }
    return index;
}

// The checksum of a cell: the result's type, then for each pair whether it has a value, and its bytes. The generated program
// does the same with clang's.
static uint32_t wf_ct_cell(const WfCtOp* op, uint32_t left, uint32_t right)
{
    static WfCtValue a[BUSTER_WF_CT_VALUES], b[BUSTER_WF_CT_VALUES];
    const uint32_t na = wf_ct_values(left, a);
    const uint32_t nb = op->form == WF_CT_PREFIX || op->form == WF_CT_CAST ? 1u : wf_ct_values(right, b);
    uint32_t hash = UINT32_C(2166136261);
    for (uint32_t i = 0u; i < na * nb; i += 1u)
    {
        const WfConst r = wf_ct_apply(op, &a[i / nb].c, &b[i % nb].c, right, i);
        const uint8_t head[2] = { (uint8_t)wf_ct_index(r.type), wf_const_known(&r) ? 1u : 0u };
        uint8_t bytes[32] = { 0 };
        const uint32_t size = wf_ct_bytes(&r, bytes);
        hash = wf_ct_hash(wf_ct_hash(hash, head, 2u), bytes, wf_const_known(&r) ? size : 0u);
    }
    return hash;
}

// ---------------------------------------------------------------------------
// 2. operators.tsv: OP, LEFT, and a checksum for each right type, `-` where the operator isn't valid
// ---------------------------------------------------------------------------

static bool wf_ct_operators(const char* dir)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/operators.tsv", dir);
    FILE* const file = fopen(path, "r");
    char line[1024];
    uint32_t cells = 0u;
    uint32_t wrong = 0u;
    uint32_t row = 0u;
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char* rest = NULL;
        const char* const name = strtok_r(line, "\t\n", &rest);
        const char* const left_name = strtok_r(NULL, "\t\n", &rest);
        if (name != NULL && left_name != NULL && strncmp(name, "//", 2u) != 0)
        {
            const uint32_t op = row / BUSTER_WF_CT_TYPES;
            const uint32_t left = row % BUSTER_WF_CT_TYPES;
            if (op >= BUSTER_WF_CT_OPS || strcmp(name, ct_ops[op].name) != 0 || strcmp(left_name, ct_names[left]) != 0)
            {
                fprintf(stderr, "FAIL [const operators]: row %u is %s, %s\n", row, name, left_name);
                wrong += 1u;
            }
            for (uint32_t right = 0u; right < BUSTER_WF_CT_TYPES && op < BUSTER_WF_CT_OPS; right += 1u)
            {
                const char* const want = strtok_r(NULL, "\t\n", &rest);
                char got[16] = "-";
                if (wf_ct_valid(&ct_ops[op], left, right))
                {
                    snprintf(got, sizeof(got), "%08x", wf_ct_cell(&ct_ops[op], left, right));
                    cells += 1u;
                }
                if (want == NULL || strcmp(want, got) != 0)
                {
                    wrong += 1u;
                    if (wrong <= 20u)
                    {
                        fprintf(stderr, "FAIL [const operators]: %s: see --const-row CLANG '%s' '%s' '%s'\n", want == NULL ? "a cell is missing" : "clang's results differ",
                                ct_ops[op].name, ct_names[left], ct_names[right]);
                    }
                }
            }
            row += 1u;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    const bool ok = wrong == 0u && row == BUSTER_WF_CT_OPS * BUSTER_WF_CT_TYPES && !ct_eng.failed;
    printf("  operators: %u cells of operator x type x type, %u wrong%s\n", cells, wrong, ok || wrong != 0u ? "" : " (rows are missing, or the engine failed)");
    return ok;
}

// Writes a program that prints OP's rows as clang has them, or with PAIRS the bytes of the cell [LEFT][RIGHT].
static bool wf_ct_program(const char* path, const WfCtOp* op, uint32_t only_left, uint32_t only_right)
{
    static WfCtValue a[BUSTER_WF_CT_VALUES], b[BUSTER_WF_CT_VALUES];
    const bool pairs = only_left < BUSTER_WF_CT_TYPES;
    FILE* const file = fopen(path, "w");
    if (file != NULL)
    {
        fprintf(file, "#include <stdio.h>\n#include <stdint.h>\n#define TYPE(e) _Generic((e)");
        for (uint32_t i = 0u; i < BUSTER_WF_CT_TYPES; i += 1u)
        {
            fprintf(file, ", %s: %u", ct_names[i], i);
        }
        fprintf(file, ")\nstatic uint32_t h;\nstatic void eat(const uint8_t* p, uint32_t n) { for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; }\n"
                      "static void cell(const void* p, uint32_t size, const char* known, uint32_t type)\n{\n    h = 2166136261u;\n"
                      "    for (uint32_t i = 0; known[i]; i++) { uint8_t head[2] = { (uint8_t)type, known[i] == '1' }; eat(head, 2); if (head[1]) eat((const uint8_t*)p + i * size, size); }\n"
                      "    printf(\"\\t%%08x\", h);\n}\n"
                      "static void show(const void* p, uint32_t size, const char* known, uint32_t type)\n{\n"
                      "    for (uint32_t i = 0; known[i]; i++) { printf(\"%%u %%c\", type, known[i]); for (uint32_t k = 0; k < size && known[i] == '1'; k++) printf(\" %%02x\", ((const uint8_t*)p)[i * size + k]); printf(\"\\n\"); }\n}\n");
        for (uint32_t pass = 0u; pass < 2u; pass += 1u)
        {
            fprintf(file, pass == 0u ? "" : "int main(void)\n{\n    (void)cell; (void)show;\n");
            for (uint32_t left = 0u; left < BUSTER_WF_CT_TYPES; left += 1u)
            {
                if (pass == 1u && !pairs)
                {
                    fprintf(file, "    printf(\"%s%s\\t%s\");\n", op->name, op->name[0] == '%' ? "%" : "", ct_names[left]);
                }
                for (uint32_t right = 0u; right < BUSTER_WF_CT_TYPES; right += 1u)
                {
                    const bool wanted = !pairs || (left == only_left && right == only_right);
                    if (wanted && !wf_ct_valid(op, left, right))
                    {
                        fprintf(file, pass == 1u ? "    printf(\"\\t-\");\n" : "");
                    }
                    else if (wanted && pass == 0u)
                    {
                        const uint32_t na = wf_ct_values(left, a);
                        const uint32_t nb = op->form == WF_CT_PREFIX || op->form == WF_CT_CAST ? 1u : wf_ct_values(right, b);
                        char text[600];
                        char known[BUSTER_WF_CT_VALUES * BUSTER_WF_CT_VALUES + 1u] = "";
                        // The operator on the second values, 1 or 1.5, gives the result's type.
                        wf_ct_text(op, a[1].text, nb > 1u ? b[1].text : "", right, 0u, text, sizeof(text));
                        fprintf(file, "#define T%u_%u TYPE%s\nstatic const __typeof__(%s) r%u_%u[] = {\n", left, right, text, text, left, right);
                        for (uint32_t i = 0u; i < na * nb; i += 1u)
                        {
                            const bool by_zero = wf_ct_by_zero(op, &a[i / nb].c, &b[i % nb].c);
                            wf_ct_text(op, a[i / nb].text, b[i % nb].text, right, i, text, sizeof(text));
                            fprintf(file, "%s,\n", by_zero ? "0" : text);
                            known[i] = by_zero ? '0' : '1';
                        }
                        fprintf(file, "};\nstatic const char k%u_%u[] = \"%s\";\n", left, right, known);
                    }
                    else if (wanted)
                    {
                        fprintf(file, "    %s(r%u_%u, sizeof(r%u_%u[0]), k%u_%u, T%u_%u);\n", pairs ? "show" : "cell", left, right, left, right, left, right, left, right);
                    }
                }
                fprintf(file, pass == 1u && !pairs ? "    printf(\"\\n\");\n" : "");
            }
        }
        fprintf(file, "    return 0;\n}\n");
    }
    return file != NULL && fclose(file) == 0;
}

static bool wf_ct_refresh(const char* clang, const char* dir)
{
    char work[] = "/tmp/wf_const.XXXXXX";
    char command[3u * PATH_MAX];
    bool ok = mkdtemp(work) != NULL;
    for (uint32_t op = 0u; op < BUSTER_WF_CT_OPS && ok; op += 1u)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%02u.c", work, op);
        ok = wf_ct_program(path, &ct_ops[op], BUSTER_WF_CT_TYPES, 0u);
    }
    snprintf(command, sizeof(command),
             "cd '%s' && ls *.c | xargs -P \"$(nproc)\" -I{} sh -c '\"$0\" -std=gnu17 -w -O0 {} -o {}.exe && ./{}.exe > {}.tsv' '%s' && "
             "{ printf '// Written by wf_opt_test --const-refresh (src/tests/compiler/constant.c). OP, LEFT, a checksum of clang'\"'\"'s results for each right type.\\n'; "
             "cat ??.c.tsv; } > operators.tsv",
             work, clang);
    ok = ok && system(command) == 0;
    snprintf(command, sizeof(command), "cp '%s/operators.tsv' '%s/operators.tsv'; rm -rf '%s'", work, dir, work);
    return ok && system(command) == 0;
}

static uint32_t wf_ct_find(const char* name)
{
    uint32_t index = 0u;
    while (index < BUSTER_WF_CT_TYPES && strcmp(ct_names[index], name) != 0)
    {
        index += 1u;
    }
    return index;
}

// Prints each pair of a cell, with a mark where the engine's bytes aren't clang's.
static bool wf_ct_row(const char* clang, const char* op_name, const char* left_name, const char* right_name)
{
    static WfCtValue a[BUSTER_WF_CT_VALUES], b[BUSTER_WF_CT_VALUES];
    const uint32_t left = wf_ct_find(left_name);
    const uint32_t right = wf_ct_find(right_name);
    uint32_t op = 0u;
    while (op < BUSTER_WF_CT_OPS && strcmp(ct_ops[op].name, op_name) != 0)
    {
        op += 1u;
    }
    char path[] = "/tmp/wf_const.XXXXXX.c";
    char command[2u * PATH_MAX];
    const bool valid = op < BUSTER_WF_CT_OPS && left < BUSTER_WF_CT_TYPES && right < BUSTER_WF_CT_TYPES && wf_ct_valid(&ct_ops[op], left, right);
    const int fd = valid ? mkstemps(path, 2) : -1;
    snprintf(command, sizeof(command), "'%s' -std=gnu17 -w -O0 '%s' -o '%s.exe' && '%s.exe'; rm -f '%s.exe'", clang, path, path, path, path);
    FILE* const pipe = fd >= 0 && close(fd) == 0 && wf_ct_program(path, &ct_ops[op], left, right) ? popen(command, "r") : NULL;
    uint32_t wrong = 0u;
    if (pipe != NULL)
    {
        const uint32_t na = wf_ct_values(left, a);
        const uint32_t nb = ct_ops[op].form == WF_CT_PREFIX || ct_ops[op].form == WF_CT_CAST ? 1u : wf_ct_values(right, b);
        for (uint32_t i = 0u; i < na * nb; i += 1u)
        {
            char want[256] = "";
            char got[256];
            char text[600];
            const WfConst r = wf_ct_apply(&ct_ops[op], &a[i / nb].c, &b[i % nb].c, right, i);
            uint8_t bytes[32] = { 0 };
            const uint32_t size = wf_const_known(&r) ? wf_ct_bytes(&r, bytes) : 0u;
            int n = snprintf(got, sizeof(got), "%u %c", wf_ct_index(r.type), wf_const_known(&r) ? '1' : '0');
            for (uint32_t k = 0u; k < size; k += 1u)
            {
                n += snprintf(got + n, sizeof(got) - (size_t)n, " %02x", bytes[k]);
            }
            const bool answered = fgets(want, sizeof(want), pipe) != NULL;
            want[strcspn(want, "\n")] = '\0';
            const bool same = answered && strcmp(want, got) == 0;
            wrong += same ? 0u : 1u;
            wf_ct_text(&ct_ops[op], a[i / nb].text, b[i % nb].text, right, i, text, sizeof(text));
            printf("%s %s\n     clang  %s\n     buster %s\n", same ? "    " : "BAD ", text, want, got);
        }
        pclose(pipe);
        (void)remove(path);
    }
    else
    {
        fprintf(stderr, "wf_opt_test --const-row: no such cell\n");
    }
    return pipe != NULL && wrong == 0u;
}

// ---------------------------------------------------------------------------
// 3. forms.tsv: a reader of the forms, which computes with the engine's operations
// ---------------------------------------------------------------------------

// What waits on the reader's stack: an operator, or something open that a `)` ends.
typedef enum WfCtWait
{
    WF_CT_W_GROUP,
    WF_CT_W_SIZE, // `sizeof(int[`
    WF_CT_W_OFFSET,
    WF_CT_W_POPCOUNT,
    WF_CT_W_ABS,
    WF_CT_W_ASKS,
    WF_CT_W_CHOOSE, // the arm that __builtin_choose_expr takes, up to its comma
    WF_CT_W_BINARY,
    WF_CT_W_PREFIX,
    WF_CT_W_CAST,
    WF_CT_W_QUESTION,
    WF_CT_W_COLON,
    WF_CT_W_ELVIS,
} WfCtWait;

typedef struct WfCtWaiting WfCtWaiting;
struct WfCtWaiting
{
    uint8_t wait;
    uint8_t token;
    uint32_t precedence; // 0 for what is open
    WfType type;
};

#define BUSTER_WF_CT_STACK 512u
typedef struct WfCtReader WfCtReader;
struct WfCtReader
{
    const char* at;
    bool bad;
    uint32_t values;
    uint32_t waits;
    WfConst value[BUSTER_WF_CT_STACK];
    WfCtWaiting wait[BUSTER_WF_CT_STACK];
};

static bool wf_ct_take(WfCtReader* r, const char* word)
{
    r->at += strspn(r->at, " ");
    const size_t n = strlen(word);
    const bool taken = strncmp(r->at, word, n) == 0;
    r->at += taken ? n : 0u;
    return taken;
}

// Passes everything up to the parenthesis that closes one opened before.
static void wf_ct_skip_group(WfCtReader* r)
{
    uint32_t depth = 1u;
    while (*r->at != '\0' && depth > 0u)
    {
        depth += *r->at == '(' ? 1u : 0u;
        depth -= *r->at == ')' ? 1u : 0u;
        r->at += 1;
    }
}

static void wf_ct_push(WfCtReader* r, WfConst c)
{
    r->bad = r->bad || r->values == BUSTER_WF_CT_STACK;
    if (!r->bad)
    {
        r->value[r->values] = c;
        r->values += 1u;
    }
}

static void wf_ct_wait(WfCtReader* r, WfCtWait wait, uint8_t token, uint32_t precedence, WfType type)
{
    r->bad = r->bad || r->waits == BUSTER_WF_CT_STACK;
    if (!r->bad)
    {
        r->wait[r->waits] = (WfCtWaiting){
            .wait = (uint8_t)wait,
            .token = token,
            .precedence = precedence,
            .type = type,
        };
        r->waits += 1u;
    }
}

static WfConst wf_ct_not_constant(void)
{
    return wf_const_unknown(wf_type_int(WF_RANK_INT, false), WF_REASON_OBJECT);
}

static WfConst wf_ct_size(__int128 value, bool iso)
{
    WfConst c = wf_const_integer(value, BUSTER_WF_TARGET_SIZE_T);
    c.facts = wf_facts_at_most(c.facts, WF_ANSWER_YES, iso ? WF_ANSWER_YES : WF_ANSWER_NO);
    return c;
}

// What an operand gives inside what was open: a builtin's value, or an array's size.
static WfConst wf_ct_closed(WfCtWait wait, WfConst x)
{
    const WfType int_type = wf_type_int(WF_RANK_INT, false);
    const bool known = wf_const_known(&x);
    const int64_t n = x.kind == WF_CONST_INT ? (int64_t)x.integer : 0;
    WfConst c = x;
    if (wait == WF_CT_W_SIZE)
    {
        // Such a size is a constant only if the array's own is accepted.
        const bool constant = known && wf_facts_accepted(x.facts) == WF_ANSWER_YES;
        c = constant ? wf_ct_size(n * 4, wf_facts_iso(x.facts) == WF_ANSWER_YES) : wf_const_unknown(BUSTER_WF_TARGET_SIZE_T, WF_REASON_VARIABLE_SIZE);
    }
    else if (wait == WF_CT_W_ASKS)
    {
        c = wf_const_asked(known);
    }
    else if (wait == WF_CT_W_OFFSET)
    {
        c = known ? wf_const_builtin(4 * n, BUSTER_WF_TARGET_SIZE_T, x.facts) : wf_const_unknown(BUSTER_WF_TARGET_SIZE_T, WF_REASON_OBJECT);
    }
    else if (wait == WF_CT_W_POPCOUNT || wait == WF_CT_W_ABS)
    {
        const int64_t value = wait == WF_CT_W_ABS ? (n < 0 ? -n : n) : __builtin_popcount((uint32_t)n);
        c = known ? wf_const_builtin(value, int_type, x.facts) : wf_ct_not_constant();
    }
    return c;
}

// Applies the operator on top of the stack.
static void wf_ct_reduce(WfCtReader* r)
{
    const WfCtWaiting w = r->wait[r->waits - 1u];
    const uint32_t operands = w.wait == WF_CT_W_BINARY ? 2u : (w.wait == WF_CT_W_COLON || w.wait == WF_CT_W_ELVIS ? 3u : 1u);
    r->waits -= 1u;
    r->bad = r->bad || r->values < operands || w.wait == WF_CT_W_QUESTION;
    if (!r->bad)
    {
        r->values -= operands - 1u;
        WfConst* const v = &r->value[r->values - 1u];
        switch (w.wait)
        {
            case WF_CT_W_BINARY: v[0] = wf_const_binary(&ct_eng, w.token, v[0], v[1]); break;
            case WF_CT_W_PREFIX: v[0] = wf_const_unary(&ct_eng, w.token, v[0]); break;
            case WF_CT_W_CAST: v[0] = wf_const_cast(&ct_eng, v[0], w.type); break;
            default: v[0] = wf_const_select(&ct_eng, v[0], v[1], v[2], w.wait == WF_CT_W_ELVIS); break;
        }
    }
}

// Applies the operators that bind at least as tightly.
static void wf_ct_reduce_to(WfCtReader* r, uint32_t precedence)
{
    while (!r->bad && r->waits > 0u && r->wait[r->waits - 1u].precedence >= precedence)
    {
        wf_ct_reduce(r);
    }
}

static WfConst wf_ct_number(WfCtReader* r)
{
    WfConst c;
    const size_t digits = strspn(r->at, "0123456789");
    const char* end = NULL;
    if (r->at[digits] == '.' || r->at[digits] == 'e')
    {
        const WfType type = wf_ct_type(15u);
        const WfReal value = wf_real_parse(WF_REAL_F64, r->at, &end);
        // By the engine's pool of literals, whose one entry is this one.
        ct_eng.f64_pool[0] = (uint64_t)wf_real_bits(WF_REAL_F64, value);
        ct_eng.f64_kind[0] = WF_FLOAT_LIT_DOUBLE;
        ct_eng.f64_count = 1u;
        c = wf_const_literal_real(&ct_eng, 0u);
        r->bad = r->bad || c.type.word != type.word;
        if (*end == 'i')
        {
            c = wf_const_real(wf_real_zero(), wf_ct_type(19u), false);
            c.real.im = value;
            end += 1;
        }
    }
    else
    {
        char* number_end = NULL;
        const long value = strtol(r->at, &number_end, 10);
        end = number_end;
        c = wf_const_integer(value, wf_type_int(*end == 'l' ? WF_RANK_LONG : WF_RANK_INT, false));
        end += *end == 'l' ? 1 : 0;
    }
    r->at = end;
    return c;
}

// Reads an operand, or a prefix or an opening before one; whether the operand is complete.
static bool wf_ct_operand(WfCtReader* r)
{
    static const struct
    {
        const char* text;
        uint32_t type;
    } casts[] = {
        { "(int)", 6u }, { "(char)", 1u }, { "(_Bool)", 0u }, { "(unsigned char)", 3u }, { "(double)", 15u }, { "(long)", 8u }, { "(__int128)", 12u },
    };
    static const struct
    {
        const char* text;
        uint8_t wait;
    } opens[] = {
        { "sizeof(int[", WF_CT_W_SIZE }, { "__builtin_offsetof(struct S, a[", WF_CT_W_OFFSET }, { "__builtin_popcount(", WF_CT_W_POPCOUNT }, { "__builtin_abs(", WF_CT_W_ABS },
        { "__builtin_constant_p(", WF_CT_W_ASKS }, { "__builtin_choose_expr(1,", WF_CT_W_CHOOSE },
    };
    static const struct
    {
        const char* text;
        uint8_t token;
    } prefixes[] = { { "-", WF_TOK_MINUS }, { "+", WF_TOK_PLUS }, { "!", WF_TOK_LNOT }, { "~", WF_TOK_BITNOT } };
    static const struct
    {
        const char* text;
        int64_t value;
        uint32_t type;
    } names[] = { { "__INT_MAX__", INT_MAX, 6u }, { "__LONG_MAX__", LONG_MAX, 8u }, { "'a'", 'a', 6u }, { "__builtin_strlen(\"abc\")", 3, 9u } };
    const WfType none = wf_type_int(WF_RANK_INT, false);
    bool complete = false;
    bool taken = false;
    for (uint32_t i = 0u; i < sizeof(casts) / sizeof(casts[0]) && !taken; i += 1u)
    {
        taken = wf_ct_take(r, casts[i].text);
        complete = taken && wf_ct_take(r, "{ 3 }");
        if (complete)
        {
            wf_ct_push(r, wf_const_folded(wf_const_integer(3, wf_ct_type(casts[i].type))));
        }
        else if (taken)
        {
            wf_ct_wait(r, WF_CT_W_CAST, 0u, BUSTER_WF_PP_PREC_PREFIX, wf_ct_type(casts[i].type));
        }
    }
    for (uint32_t i = 0u; i < sizeof(opens) / sizeof(opens[0]) && !taken; i += 1u)
    {
        taken = wf_ct_take(r, opens[i].text);
        if (taken)
        {
            wf_ct_wait(r, (WfCtWait)opens[i].wait, 0u, 0u, none);
        }
    }
    for (uint32_t i = 0u; i < sizeof(prefixes) / sizeof(prefixes[0]) && !taken; i += 1u)
    {
        taken = wf_ct_take(r, prefixes[i].text);
        if (taken)
        {
            wf_ct_wait(r, WF_CT_W_PREFIX, prefixes[i].token, BUSTER_WF_PP_PREC_PREFIX, none);
        }
    }
    for (uint32_t i = 0u; i < sizeof(names) / sizeof(names[0]) && !taken; i += 1u)
    {
        taken = wf_ct_take(r, names[i].text);
        complete = taken;
        if (taken)
        {
            wf_ct_push(r, wf_const_integer(names[i].value, wf_ct_type(names[i].type)));
        }
    }
    if (taken || wf_ct_take(r, "__extension__ "))
    {
    }
    else if (wf_ct_take(r, "(void *)"))
    {
        wf_ct_wait(r, WF_CT_W_CAST, 0u, BUSTER_WF_PP_PREC_PREFIX, wf_type_of_word(wf_ty_ptr(wf_ty_void(), 0u)));
    }
    else if (wf_ct_take(r, "_Generic("))
    {
        // Each form's one association is the one that is chosen.
        r->at += strcspn(r->at, ":");
        r->at += *r->at == ':' ? 1 : 0;
        wf_ct_wait(r, WF_CT_W_GROUP, 0u, 0u, none);
    }
    else if (wf_ct_take(r, "("))
    {
        wf_ct_wait(r, WF_CT_W_GROUP, 0u, 0u, none);
    }
    else
    {
        complete = true;
        if (*r->at >= '0' && *r->at <= '9')
        {
            wf_ct_push(r, wf_ct_number(r));
        }
        else if (wf_ct_take(r, "sizeof(") || wf_ct_take(r, "__alignof__("))
        {
            wf_ct_push(r, wf_ct_size(8, true));
            wf_ct_skip_group(r);
        }
        else if (wf_ct_take(r, "_Alignof("))
        {
            wf_ct_push(r, wf_ct_size(4, *r->at != 'x')); // of an expression it is GNU C's
            wf_ct_skip_group(r);
        }
        else if (wf_ct_take(r, "&x"))
        {
            wf_ct_push(r, wf_const_address_of(&ct_eng, wf_const_object(1u, WF_BASE_STATIC, 0, none), false));
        }
        else if (wf_ct_take(r, "k") || wf_ct_take(r, "z"))
        {
            wf_ct_push(r, wf_const_folded(wf_const_integer(r->at[-1] == 'k' ? 4 : 0, none)));
        }
        else
        {
            r->bad = r->bad || !(wf_ct_take(r, "f()") || wf_ct_take(r, "x = 1") || wf_ct_take(r, "x"));
            wf_ct_push(r, wf_ct_not_constant());
        }
    }
    return complete;
}

// Reads what stands behind an operand; whether another operand has to follow.
static bool wf_ct_operator(WfCtReader* r)
{
    const WfType none = wf_type_int(WF_RANK_INT, false);
    bool expects = true;
    uint32_t open = r->waits;
    while (open > 0u && r->wait[open - 1u].precedence != 0u)
    {
        open -= 1u;
    }
    const WfCtWait inside = open > 0u ? (WfCtWait)r->wait[open - 1u].wait : WF_CT_W_GROUP;
    r->at += strspn(r->at, " ");
    // The longest binary operator that stands there.
    uint32_t best = BUSTER_WF_CT_OPS;
    for (uint32_t i = 0u; i < BUSTER_WF_CT_OPS && ct_ops[i].form == WF_CT_BINARY; i += 1u)
    {
        const size_t n = strlen(ct_ops[i].name);
        best = strncmp(r->at, ct_ops[i].name, n) == 0 && (best == BUSTER_WF_CT_OPS || n > strlen(ct_ops[best].name)) ? i : best;
    }
    const bool bracket = inside == WF_CT_W_SIZE || inside == WF_CT_W_OFFSET;
    if (best < BUSTER_WF_CT_OPS)
    {
        const uint32_t precedence = wf_pp_binop_prec(ct_ops[best].token);
        r->at += strlen(ct_ops[best].name);
        wf_ct_reduce_to(r, precedence);
        wf_ct_wait(r, WF_CT_W_BINARY, ct_ops[best].token, precedence, none);
    }
    else if (wf_ct_take(r, "?:"))
    {
        wf_ct_reduce_to(r, 3u);
        wf_ct_push(r, r->value[r->values - 1u]);
        wf_ct_wait(r, WF_CT_W_ELVIS, 0u, 2u, none);
    }
    else if (wf_ct_take(r, "?"))
    {
        wf_ct_reduce_to(r, 3u);
        wf_ct_wait(r, WF_CT_W_QUESTION, 0u, 2u, none);
    }
    else if (wf_ct_take(r, ":"))
    {
        while (!r->bad && r->waits > open && r->wait[r->waits - 1u].wait != WF_CT_W_QUESTION)
        {
            wf_ct_reduce(r);
        }
        r->bad = r->bad || r->waits == open;
        r->waits -= r->bad ? 0u : 1u;
        wf_ct_wait(r, WF_CT_W_COLON, 0u, 2u, none);
    }
    else if (open > 0u && wf_ct_take(r, bracket ? "])" : (inside == WF_CT_W_CHOOSE ? "," : ")")))
    {
        wf_ct_reduce_to(r, 1u);
        r->waits -= r->bad ? 0u : 1u;
        if (inside == WF_CT_W_CHOOSE)
        {
            wf_ct_skip_group(r);
        }
        if (!r->bad)
        {
            r->value[r->values - 1u] = wf_ct_closed(inside, r->value[r->values - 1u]);
        }
        expects = false;
    }
    else if (wf_ct_take(r, ","))
    {
        wf_ct_reduce_to(r, 1u);
        wf_ct_wait(r, WF_CT_W_BINARY, WF_TOK_COMMA, 1u, none);
    }
    else
    {
        r->bad = true;
    }
    return expects;
}

// The constant of a whole text; *ok is whether it was read to its end.
static WfConst wf_ct_read(const char* text, bool* ok)
{
    static WfCtReader reader;
    WfCtReader* const r = &reader;
    r->at = text;
    r->bad = false;
    r->values = 0u;
    r->waits = 0u;
    bool expects = true;
    while (!r->bad && (expects || *r->at != '\0'))
    {
        expects = expects ? !wf_ct_operand(r) : wf_ct_operator(r);
    }
    wf_ct_reduce_to(r, 1u);
    *ok = !r->bad && r->values == 1u && r->waits == 0u;
    return *ok ? r->value[0] : wf_ct_not_constant();
}

static bool wf_ct_forms(const char* dir)
{
    static const char* const answers[] = { "no", "not evaluated", "yes" };
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/forms.tsv", dir);
    FILE* const file = fopen(path, "r");
    char line[1024];
    uint32_t forms = 0u;
    uint32_t wrong = 0u;
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char* rest = NULL;
        const char* const form = strtok_r(line, "\t\n", &rest);
        const char* const clang = strtok_r(NULL, "\t\n", &rest);
        const char* const gcc = strtok_r(NULL, "\t\n", &rest);
        const char* const accepted = strtok_r(NULL, "\t\n", &rest);
        const char* const iso = strtok_r(NULL, "\t\n", &rest);
        if (form != NULL && strncmp(form, "//", 2u) != 0)
        {
            bool whole = false;
            const WfConst c = wf_ct_read(form, &whole);
            const bool known = wf_const_known(&c);
            const char* const got_accepted = answers[wf_facts_accepted(c.facts)];
            const char* const got_iso = answers[wf_facts_iso(c.facts)];
            const bool read = whole && gcc != NULL && accepted != NULL && iso != NULL;
            forms += 1u;
            if (!read || known != (strncmp(clang, "yes", 3u) == 0) || strcmp(accepted, got_accepted) != 0 || strcmp(iso, got_iso) != 0)
            {
                wrong += 1u;
                fprintf(stderr, "FAIL [const forms]: %s: %s, accepted: %s, ISO: %s%s\n", form, known ? "a value" : "no value", got_accepted, got_iso, read ? "" : " (not read to its end)");
            }
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    printf("  forms: %u, %u wrong\n", forms, wrong);
    return forms >= 100u && wrong == 0u;
}

// ---------------------------------------------------------------------------
// 4. Addresses, and the subobject that one designates
// ---------------------------------------------------------------------------

static uint32_t ct_address_wrong;
static void wf_ct_check(bool ok, const char* what)
{
    if (!ok)
    {
        ct_address_wrong += 1u;
        fprintf(stderr, "FAIL [const address]: %s\n", what);
    }
}

static WfConst wf_ct_plus(WfConst p, int64_t n)
{
    return wf_const_binary(&ct_eng, WF_TOK_PLUS, p, wf_const_integer(n, wf_type_int(WF_RANK_LONG, false)));
}

static bool wf_ct_reads(WfConst p)
{
    const WfConst x = wf_const_target(&ct_eng, p, false);
    return wf_const_readable(&ct_eng, &x);
}

static bool wf_ct_int_is(WfConst c, int64_t value)
{
    return wf_const_known(&c) && c.kind == WF_CONST_INT && c.integer == value;
}

static bool wf_ct_unknown_for(WfConst c, WfConstReason reason)
{
    return !wf_const_known(&c) && c.reason == reason;
}

static bool wf_ct_addresses(void)
{
    WfEngine* const eng = &ct_eng;
    const WfType int_type = wf_type_int(WF_RANK_INT, false);
    const WfType long_type = wf_type_int(WF_RANK_LONG, false);
    const WfType row = wf_type_of_word(wf_make_array_type_cold(eng, int_type.word, 4u, wf_walk_type()));
    const WfType table = wf_type_of_word(wf_make_array_type_cold(eng, row.word, 3u, wf_walk_type()));
    const WfType int_pointer = wf_type_of_word(wf_ty_ptr(int_type.word, 0u));
    const WfType unsigned_pointer = wf_type_of_word(wf_ty_ptr(wf_type_int(WF_RANK_INT, true).word, 0u));
    const WfType void_pointer = wf_type_of_word(wf_ty_ptr(wf_ty_void(), 0u));
    const WfConst zero = wf_const_truth_value(false);
    ct_address_wrong = 0u;

    const WfConst p = wf_const_decay(eng, wf_const_object(1u, WF_BASE_STATIC, 100, row));
    wf_ct_check(p.address.offset == 100 && p.address.elements == 4u && p.address.index == 0u && p.type.word == int_pointer.word, "an array gives a pointer to its first element");
    wf_ct_check(wf_facts_accepted(p.facts) == WF_ANSWER_NO, "an address is no integer constant expression");
    const WfConst p2 = wf_ct_plus(p, 2);
    wf_ct_check(p2.address.offset == 108 && p2.address.index == 2u && wf_ct_reads(p2), "p + 2 designates the third element");
    const WfConst p4 = wf_ct_plus(p, 4);
    wf_ct_check(p4.address.designates && !wf_ct_reads(p4) && wf_ct_reads(wf_ct_plus(p4, -1)), "one past the end can't be read, the element before it can");
    const WfConst p5 = wf_ct_plus(p, 5);
    wf_ct_check(wf_const_known(&p5) && p5.address.offset == 120 && !p5.address.designates && !wf_ct_reads(wf_ct_plus(p5, -4)), "past that the address stays, and designates nothing any more");
    wf_ct_check(!wf_ct_plus(p, -1).address.designates && wf_ct_plus(p, -1).address.offset == 96, "before the array");
    wf_ct_check(!wf_ct_plus(p, INT64_MAX).address.designates && !wf_ct_plus(p, INT64_C(1) << 32).address.designates, "far outside");
    const WfConst swapped = wf_const_binary(eng, WF_TOK_PLUS, wf_const_integer(2, int_type), p);
    wf_ct_check(swapped.address.offset == 108 && swapped.address.index == 2u, "2 + p");

    const WfConst first = wf_const_decay(eng, wf_const_object(1u, WF_BASE_STATIC, 0, table));
    const WfConst second = wf_const_target(eng, wf_ct_plus(first, 1), false);
    const WfConst inner = wf_const_decay(eng, second);
    wf_ct_check(second.address.offset == 16 && inner.address.elements == 4u && wf_ct_reads(wf_ct_plus(inner, 3)) && !wf_ct_reads(wf_ct_plus(inner, 4)), "a row of a table ends with the row");
    wf_ct_check(!wf_const_decay(eng, wf_const_target(eng, wf_ct_plus(first, 3), false)).address.designates, "a row past the table");

    const WfConst member = wf_const_member(wf_const_object(1u, WF_BASE_STATIC, 0, row), 8, int_type);
    const WfConst to_member = wf_const_address_of(&ct_eng, member, false);
    wf_ct_check(wf_const_readable(&ct_eng, &member) && wf_ct_reads(to_member) && to_member.address.elements == 1u && !wf_ct_reads(wf_ct_plus(to_member, 1)), "a member is an object by itself");
    const WfConst outside = wf_const_member(wf_const_target(eng, wf_ct_plus(first, 3), false), 8, int_type);
    wf_ct_check(!wf_const_readable(&ct_eng, &outside), "a member of what is past the end");

    wf_ct_check(wf_ct_reads(wf_const_cast(eng, p2, int_pointer)), "a cast to the same type keeps the subobject");
    wf_ct_check(!wf_ct_reads(wf_const_cast(eng, p2, unsigned_pointer)), "a cast to another type loses it");
    const WfConst there_and_back = wf_const_cast(eng, wf_const_cast(eng, p2, void_pointer), int_pointer);
    wf_ct_check(!wf_ct_reads(there_and_back) && there_and_back.address.offset == 108, "through void * and back");
    const WfConst number = wf_const_cast(eng, p2, long_type);
    wf_ct_check(number.kind == WF_CONST_ADDRESS && number.type.word == long_type.word && wf_ct_plus(number, 3).address.offset == 111, "an integer that holds an address counts in bytes");
    wf_ct_check(!number.address.designates, "and designates nothing");
    wf_ct_check(!wf_ct_reads(wf_const_cast(eng, number, int_pointer)), "through an integer and back");
    wf_ct_check(wf_ct_unknown_for(wf_const_cast(eng, p2, int_type), WF_REASON_NARROW_ADDRESS), "an int holds no address");
    wf_ct_check(wf_ct_unknown_for(wf_const_cast(eng, p2, wf_type_int(WF_RANK_INT128, false)), WF_REASON_NARROW_ADDRESS), "an __int128 in an object file neither");
    wf_ct_check(wf_ct_int_is(wf_const_cast(eng, p2, wf_type_int(WF_RANK_BOOL, false)), 1), "(_Bool)p");

    const WfConst difference = wf_const_binary(eng, WF_TOK_MINUS, p4, p);
    wf_ct_check(wf_ct_int_is(difference, 4) && difference.type.word == long_type.word && wf_facts_accepted(difference.facts) == WF_ANSWER_NO, "p + 4 - p");
    wf_ct_check(wf_ct_int_is(wf_const_binary(eng, WF_TOK_LT, p, p2), 1) && wf_ct_int_is(wf_const_binary(eng, WF_TOK_EQ, p, p2), 0) && wf_ct_int_is(wf_const_binary(eng, WF_TOK_GE, p, p2), 0), "comparisons in one object");
    // GNU C's steps without a size: 1 over `void`, 0 over an empty struct.
    eng->struct_count += 1u;
    const WfType empty = wf_type_of_word(BUSTER_WF_TY_STRUCT | (eng->struct_count << BUSTER_WF_TY_ID_SHIFT));
    eng->structs[eng->struct_count].complete = 1u;
    const WfConst none = wf_const_address_of(&ct_eng, wf_const_object(1u, WF_BASE_STATIC, 100, empty), false);
    wf_ct_check(wf_ct_plus(none, 2).address.offset == 100 && wf_ct_plus(wf_const_cast(eng, p, void_pointer), 2).address.offset == 102, "steps without a size");
    // The number of a function's type can be that of a struct.
    const WfType function_pointer = wf_type_of_word(wf_ty_fnptr_word(eng->struct_count));
    eng->structs[eng->struct_count].size = 20u;
    wf_ct_check(wf_ct_plus(wf_const_cast(eng, p, function_pointer), 3).address.offset == 103, "a function steps by 1");
    eng->structs[eng->struct_count].size = 0u;
    wf_ct_check(wf_ct_unknown_for(wf_const_binary(eng, WF_TOK_MINUS, wf_ct_plus(none, 2), none), WF_REASON_EMPTY_STEP), "the distance of two empty structs");
    eng->struct_count -= 1u;
    const WfConst other = wf_const_address_of(&ct_eng, wf_const_object(2u, WF_BASE_STATIC, 100, int_type), false);
    wf_ct_check(wf_ct_unknown_for(wf_const_binary(eng, WF_TOK_MINUS, p, other), WF_REASON_ADDRESS_OPERATION), "the difference of two objects");
    wf_ct_check(wf_ct_unknown_for(wf_const_binary(eng, WF_TOK_STAR, number, number), WF_REASON_ADDRESS_OPERATION) && wf_ct_unknown_for(wf_const_unary(eng, WF_TOK_MINUS, number), WF_REASON_ADDRESS_ARITHMETIC), "other arithmetic");

    const WfConst weak = wf_const_address_of(&ct_eng, wf_const_object(3u, WF_BASE_WEAK, 0, int_type), false);
    WfConstReason reason = WF_REASON_NONE;
    (void)wf_const_truth(eng, &weak, &reason);
    wf_ct_check(reason == WF_REASON_WEAK && wf_ct_unknown_for(wf_const_binary(eng, WF_TOK_NE, weak, zero), WF_REASON_WEAK) && wf_ct_unknown_for(wf_const_unary(eng, WF_TOK_LNOT, weak), WF_REASON_WEAK), "a weak symbol's address can be null");
    wf_ct_check(wf_ct_unknown_for(wf_const_select(eng, weak, zero, zero, false), WF_REASON_WEAK) && wf_ct_int_is(wf_const_binary(eng, WF_TOK_LAND, zero, weak), 0), "and selects nothing, unless it isn't evaluated");
    wf_ct_check(wf_ct_int_is(wf_const_binary(eng, WF_TOK_NE, zero, p), 1) && wf_ct_int_is(wf_const_binary(eng, WF_TOK_EQ, p, zero), 0), "another one's can't");
    const WfConst null = wf_const_cast(eng, zero, void_pointer);
    wf_ct_check(null.kind == WF_CONST_ADDRESS && wf_ct_int_is(wf_const_binary(eng, WF_TOK_EQ, null, zero), 1) && wf_ct_int_is(wf_const_unary(eng, WF_TOK_LNOT, null), 1) && wf_facts_accepted(null.facts) == WF_ANSWER_NO, "a null pointer");
    const WfConst high = wf_const_cast(eng, wf_const_cast(eng, wf_const_integer(-1, long_type), void_pointer), wf_type_int(WF_RANK_INT128, false));
    wf_ct_check(high.kind == WF_CONST_INT && high.integer == (__int128)UINT64_MAX, "a number as an address has no sign");

    const WfConst label_a = wf_const_object(5u, WF_BASE_LABEL, 0, void_pointer);
    const WfConst label_b = wf_const_object(6u, WF_BASE_LABEL, 0, void_pointer);
    const WfConst distance = wf_const_binary(eng, WF_TOK_MINUS, wf_ct_plus(label_a, 3), label_b);
    wf_ct_check(distance.kind == WF_CONST_LABEL_DIFFERENCE && distance.difference.label == 5u && distance.difference.minus == 6u && distance.difference.offset == 3, "&&a + 3 - &&b");
    const WfConst narrow = wf_const_cast(eng, distance, int_type);
    wf_ct_check(narrow.kind == WF_CONST_LABEL_DIFFERENCE && wf_const_known(&narrow) && wf_ct_unknown_for(wf_const_cast(eng, narrow, long_type), WF_REASON_LABEL_CAST), "it narrows to an int, and doesn't widen again");
    wf_ct_check(wf_ct_unknown_for(wf_const_cast(eng, distance, wf_type_int(WF_RANK_SHORT, false)), WF_REASON_LABEL_CAST) && wf_ct_unknown_for(wf_ct_plus(distance, 1), WF_REASON_LABEL_OPERATION), "no other operation on it");
    wf_ct_check(wf_ct_unknown_for(wf_const_unary(eng, WF_TOK_LNOT, distance), WF_REASON_LABEL_TRUTH), "nor a test");

    // What isn't known keeps its type and its reason.
    const WfConst real = wf_const_unknown(wf_ct_type(14u), WF_REASON_OBJECT);
    const WfConst chosen = wf_const_select(eng, wf_const_truth_value(true), wf_const_integer(16777217, int_type), real, false);
    wf_ct_check(wf_const_known(&chosen) && chosen.kind == WF_CONST_FLOAT && chosen.real.re.f32 == 16777216.0f, "1 ? 16777217 : f is a float");
    const WfConst untyped = wf_const_select(eng, wf_const_truth_value(true), zero, wf_const_unknown(wf_type_of_word(wf_ty_void()), WF_REASON_OBJECT), false);
    wf_ct_check(wf_ct_unknown_for(untyped, WF_REASON_SELECTED_TYPE), "1 ? 0 : g() of no known type");
    wf_ct_check(wf_ct_unknown_for(wf_const_binary(eng, WF_TOK_PLUS, wf_const_unary(eng, WF_TOK_MINUS, real), zero), WF_REASON_OBJECT) && wf_ct_unknown_for(wf_const_binary(eng, WF_TOK_SLASH, zero, zero), WF_REASON_BY_ZERO), "reasons");
    // Facts and values that neither table has.
    const WfConst most = wf_const_integer((__int128)(((unsigned __int128)1 << 127) - 1u), wf_type_int(WF_RANK_INT128, false));
    const WfConst wrapped = wf_const_binary(eng, WF_TOK_PLUS, most, wf_const_truth_value(true));
    wf_ct_check(wf_facts_accepted(wrapped.facts) == WF_ANSWER_YES && wf_facts_iso(wrapped.facts) == WF_ANSWER_NOT_EVALUATED && wrapped.integer < 0, "an __int128 overflows");
    const WfConst chosen_again = wf_const_select(eng, wf_const_truth_value(true), wf_const_truth_value(true), zero, true);
    wf_ct_check(wf_facts_accepted(chosen_again.facts) == WF_ANSWER_YES && wf_facts_iso(chosen_again.facts) == WF_ANSWER_NO, "1 ?: 0 is GNU C");
    WfConst complex = wf_const_real(wf_real_from_int(WF_REAL_F64, 1, false), wf_ct_type(19u), false);
    complex.real.im = complex.real.re;
    wf_ct_check(wf_ct_int_is(wf_const_binary(eng, WF_TOK_EQ, wf_const_cast(eng, complex, wf_ct_type(15u)), wf_const_truth_value(true)), 1), "(double)(1.0 + 1.0i) == 1");
    wf_ct_check(!ct_eng.failed, "no operation fails the unit");
    printf("  addresses: %u wrong\n", ct_address_wrong);
    return ct_address_wrong == 0u;
}

// ---------------------------------------------------------------------------
// 5. Random expressions: the facts and the value, with clang as the judge
// ---------------------------------------------------------------------------
// From the program behind the design's rules (rules.c of buster-performance's wavefront-type-constant-contracts-2026-12-23),
// which worked out the answers by itself. Here the engine's operations do. Not compared: what C17 decides against clang (a cast
// of a floating constant that isn't evaluated and doesn't fit, one to _Bool, a signed left shift that isn't representable), and
// for the ISO question GNU C that is reported wherever it stands.

#define BUSTER_WF_CT_TEXT 1024u

typedef struct WfCtExpr WfCtExpr;
struct WfCtExpr
{
    WfConst c;
    bool gnu;     // -pedantic-errors reports something in it, evaluated or not
    bool by_zero; // a floating division by zero, which has a value and isn't ISO C in a builtin
    bool skip;
    char text[BUSTER_WF_CT_TEXT];
};

static uint64_t ct_random;
static uint32_t wf_ct_random(uint32_t n)
{
    ct_random ^= ct_random << 13;
    ct_random ^= ct_random >> 7;
    ct_random ^= ct_random << 17;
    return (uint32_t)((ct_random >> 20) % n);
}

static WfCtExpr wf_ct_expr(WfConst c, const WfCtExpr* a, const WfCtExpr* b)
{
    WfCtExpr e = {
        .c = c,
    };
    const WfCtExpr* const parts[2] = { a, b };
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        e.gnu = e.gnu || (parts[i] != NULL && parts[i]->gnu);
        e.by_zero = e.by_zero || (parts[i] != NULL && parts[i]->by_zero);
        e.skip = e.skip || (parts[i] != NULL && parts[i]->skip);
    }
    return e;
}

static WfCtExpr wf_ct_leaf(bool floating)
{
    static const char* const integers[] = { "0", "1", "2", "3", "5", "31", "99", "__INT_MAX__", "'a'", "(-__INT_MAX__ - 1)", "7l", "x", "f()", "(x = 1)", "sizeof(int (*)[x])", "sizeof(int[x])", "_Alignof(x)", "k", "(int)2.0i" };
    static const char* const reals[] = { "0.0", "0.5", "1.5", "2.9", "1e30", "2.5", "1e400" };
    const char* const text = floating ? reals[wf_ct_random(7u)] : integers[wf_ct_random(19u)];
    bool whole = false;
    WfCtExpr e = wf_ct_expr(wf_ct_read(text, &whole), NULL, NULL);
    e.gnu = strcmp(text, "_Alignof(x)") == 0 || strcmp(text, "(int)2.0i") == 0;
    snprintf(e.text, sizeof(e.text), "%s", text);
    return e;
}

// The operands to build with: some of each kind, integer and floating. Each new expression takes the place of one of them, so
// they grow, and now and then a leaf starts anew.
#define BUSTER_WF_CT_POOL 48u
static WfCtExpr ct_pool[2][BUSTER_WF_CT_POOL];

static WfCtExpr wf_ct_pick(bool floating)
{
    return ct_pool[floating ? 1u : 0u][wf_ct_random(BUSTER_WF_CT_POOL)];
}

static WfCtExpr wf_ct_any(void)
{
    return wf_ct_pick(wf_ct_random(5u) == 0u);
}

static WfCtExpr wf_ct_random_cast(bool floating)
{
    static const struct
    {
        const char* text;
        uint32_t type;
    } casts[] = { { "int", 6u }, { "long", 8u }, { "unsigned", 7u }, { "signed char", 2u }, { "_Bool", 0u }, { "__int128", 12u }, { "unsigned long", 9u }, { "long long", 10u }, { "unsigned long long", 11u }, { "double", 15u }, { "float", 14u } };
    const uint32_t to = floating ? 9u + wf_ct_random(2u) : wf_ct_random(9u);
    const WfCtExpr a = wf_ct_pick(wf_ct_random(3u) != 0u);
    WfCtExpr e = wf_ct_expr(wf_const_cast(&ct_eng, a.c, wf_ct_type(casts[to].type)), &a, NULL);
    const bool written = (a.c.facts & BUSTER_WF_FACT_WRITTEN) != 0u;
    const bool met = (e.c.facts & BUSTER_WF_FACT_OVERFLOWED) != 0u;
    e.skip = e.skip || (!floating && written && (met || (to == 4u && a.c.real.re.f64 >= 2.0)));
    e.gnu = e.gnu || to == 5u;
    snprintf(e.text, sizeof(e.text), "((%s)%s)", casts[to].text, a.text);
    return e;
}

static WfCtExpr wf_ct_random_binary(bool floating)
{
    static const uint8_t numbers[] = { 13u, 14u, 15u, 16u };
    static const uint8_t integers[] = { 13u, 14u, 15u, 16u, 17u, 11u, 12u, 7u, 5u, 4u, 0u, 1u };
    const WfCtOp* const op = &ct_ops[floating ? numbers[wf_ct_random(4u)] : integers[wf_ct_random(12u)]];
    const bool comma = !floating && wf_ct_random(12u) == 0u;
    const bool logical = !comma && (op->token == WF_TOK_LOR || op->token == WF_TOK_LAND);
    const WfCtExpr a = logical ? wf_ct_any() : wf_ct_pick(floating);
    const WfCtExpr b = logical ? wf_ct_any() : wf_ct_pick(floating);
    WfCtExpr e = wf_ct_expr(wf_const_binary(&ct_eng, comma ? WF_TOK_COMMA : op->token, a.c, b.c), &a, &b);
    if (floating && op->token == WF_TOK_SLASH && wf_const_known(&b.c))
    {
        WfConstReason reason = WF_REASON_NONE;
        e.by_zero = e.by_zero || !wf_const_truth(&ct_eng, &b.c, &reason);
    }
    if (!comma && op->token == WF_TOK_SHL && wf_const_known(&e.c) && !wf_type_int_unsigned(e.c.type) && a.c.integer >= 0 && b.c.integer >= 0 && b.c.integer < wf_type_int_bits(e.c.type))
    {
        // clang reports only what doesn't fit into the unsigned type of the same size.
        e.skip = e.skip || (a.c.integer << (uint32_t)b.c.integer) >> (uint32_t)b.c.integer != a.c.integer || e.c.integer != a.c.integer << (uint32_t)b.c.integer;
    }
    snprintf(e.text, sizeof(e.text), "(%s %s %s)", a.text, comma ? "," : op->name, b.text);
    return e;
}

static WfCtExpr wf_ct_expression(bool floating)
{
    static const char* const same[][2] = { { "(", ")" }, { "(__extension__ ", ")" }, { "_Generic(0, int: ", ")" }, { "__builtin_choose_expr(1, ", ", 0)" } };
    WfCtExpr e;
    const uint32_t r = wf_ct_random(30u);
    if (r < 5u)
    {
        e = wf_ct_leaf(floating);
    }
    else if (r < 8u)
    {
        const uint32_t how = wf_ct_random(4u);
        const WfCtExpr a = wf_ct_pick(floating);
        e = a;
        snprintf(e.text, sizeof(e.text), "%s%s%s", same[how][0], a.text, same[how][1]);
    }
    else if (r < 13u)
    {
        e = wf_ct_random_cast(floating);
    }
    else if (r < 15u)
    {
        const WfCtOp* const op = &ct_ops[18u + wf_ct_random(floating ? 2u : 4u)];
        const WfCtExpr a = wf_ct_pick(floating);
        e = wf_ct_expr(wf_const_unary(&ct_eng, op->token, a.c), &a, NULL);
        snprintf(e.text, sizeof(e.text), "(%c%s)", op->name[0], a.text);
    }
    else if (r < 22u)
    {
        e = wf_ct_random_binary(floating);
    }
    else if (r < 27u)
    {
        const bool gnu = wf_ct_random(6u) == 0u;
        const bool asks = wf_ct_random(4u) == 0u;
        WfCtExpr c = asks ? wf_ct_any() : wf_ct_pick(false);
        if (asks)
        {
            char text[BUSTER_WF_CT_TEXT];
            snprintf(text, sizeof(text), "%.1000s", c.text);
            c.c = wf_const_asked(wf_const_known(&c.c));
            snprintf(c.text, sizeof(c.text), "__builtin_constant_p(%.1000s)", text);
        }
        const WfCtExpr t = gnu ? c : wf_ct_pick(floating);
        const WfCtExpr f = wf_ct_pick(floating);
        const WfCtExpr outer = wf_ct_expr(c.c, &c, &t);
        e = wf_ct_expr(wf_const_select(&ct_eng, c.c, t.c, f.c, gnu), &outer, &f);
        e.gnu = e.gnu || gnu;
        snprintf(e.text, sizeof(e.text), gnu ? "(%s%s ?: %s)" : "(%s ? %s : %s)", c.text, gnu ? "" : t.text, f.text);
    }
    else if (floating)
    {
        e = wf_ct_leaf(true);
    }
    else
    {
        const bool offset = wf_ct_random(2u) == 0u;
        const WfCtExpr a = wf_ct_pick(false);
        const int64_t value = offset ? 4 * (int64_t)(a.c.integer & 7) : __builtin_popcount((uint32_t)a.c.integer);
        const WfType type = offset ? BUSTER_WF_TARGET_SIZE_T : wf_type_int(WF_RANK_INT, false);
        e = wf_ct_expr(wf_const_known(&a.c) ? wf_const_builtin(value, type, a.c.facts) : wf_const_unknown(type, WF_REASON_OBJECT), &a, NULL);
        e.gnu = e.gnu || a.by_zero;
        snprintf(e.text, sizeof(e.text), offset ? "__builtin_offsetof(struct S, a[%s & 7])" : "__builtin_popcount(%s)", a.text);
    }
    return e;
}

// Asks clang about every expression at once: refused[i] is whether line i has an error.
static bool wf_ct_ask(const char* clang, const char* path, const char* flags, const WfCtExpr* e, uint32_t count, uint32_t question, bool* refused)
{
    FILE* const file = fopen(path, "w");
    char command[2u * PATH_MAX];
    char line[4096];
    bool ok = file != NULL;
    if (ok)
    {
        fprintf(file, "struct S { int a[8]; }; extern int x; int f(void); const int k = 4;\n");
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const __int128 v = e[i].c.integer;
            const uint32_t type = wf_ct_index(e[i].c.type);
            refused[i] = false;
            switch (question)
            {
                case 0u: fprintf(file, "enum { N%u = ((%s) != 0) };\n", i, e[i].text); break;
                case 1u: fprintf(file, "int a%u = __builtin_choose_expr((%s), 1, 2);\n", i, e[i].text); break;
                case 2u: fprintf(file, "_Static_assert((%s) == (%s), \"\");\n", e[i].text, e[i].text); break;
                default:
                    fprintf(file, "_Static_assert((%s) == (__typeof__(%s))(((unsigned __int128)0x%llxu << 64) | 0x%llxu) && sizeof(%s) == %u && _Generic((%s), %s: 1, default: 0), \"\");\n", e[i].text, e[i].text,
                            (unsigned long long)((unsigned __int128)v >> 64), (unsigned long long)v, e[i].text, (wf_type_int_bits(e[i].c.type) + 7u) / 8u, e[i].text, type < BUSTER_WF_CT_TYPES ? ct_names[type] : "void*");
                    break;
            }
        }
        ok = fclose(file) == 0;
    }
    snprintf(command, sizeof(command), "'%s' %s -ferror-limit=0 -fno-caret-diagnostics -fbracket-depth=4096 -fsyntax-only '%s' 2>&1", clang, flags, path);
    FILE* const pipe = ok ? popen(command, "r") : NULL;
    const size_t n = strlen(path);
    while (pipe != NULL && fgets(line, sizeof(line), pipe) != NULL)
    {
        const uint32_t at = strncmp(line, path, n) == 0 && line[n] == ':' ? (uint32_t)strtoul(line + n + 1u, NULL, 10) : 0u;
        if (at >= 2u && at - 2u < count && strstr(line, " error: ") != NULL)
        {
            refused[at - 2u] = true;
        }
    }
    const int status = pipe != NULL ? pclose(pipe) : -1;
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) <= 1;
}

static bool wf_ct_random_run(const char* clang, uint32_t count, uint64_t seed)
{
    static const char* const names[] = { "has a value", "accepted", "ISO C", "value" };
    ct_random = seed * UINT64_C(0x9e3779b97f4a7c15) | 1u;
    WfCtExpr* const e = calloc(count, sizeof(*e));
    bool* const refused = calloc(count, sizeof(*refused));
    char path[] = "/tmp/wf_const.XXXXXX.c";
    const int fd = mkstemps(path, 2);
    bool ok = e != NULL && refused != NULL && fd >= 0 && close(fd) == 0;
    for (uint32_t i = 0u; i < 2u * BUSTER_WF_CT_POOL && ok; i += 1u)
    {
        ct_pool[i % 2u][i / 2u] = wf_ct_leaf(i % 2u != 0u);
    }
    for (uint32_t i = 0u; i < count && ok;)
    {
        const bool floating = wf_ct_random(3u) == 0u;
        const WfCtExpr made = wf_ct_expression(floating);
        // A text that doesn't fit is cut off.
        const bool fits = strlen(made.text) < BUSTER_WF_CT_TEXT / 4u;
        ct_pool[floating ? 1u : 0u][wf_ct_random(BUSTER_WF_CT_POOL)] = fits ? made : wf_ct_leaf(floating);
        if (fits && !floating)
        {
            e[i] = made;
            i += 1u;
        }
    }
    for (uint32_t q = 0u; q < 4u && ok; q += 1u)
    {
        uint32_t yes = 0u;
        uint32_t skipped = 0u;
        uint32_t wrong = 0u;
        ok = wf_ct_ask(clang, path, q == 2u ? "-std=c17 -pedantic-errors" : "-std=gnu17 -w", e, count, q, refused);
        for (uint32_t i = 0u; i < count && ok; i += 1u)
        {
            const WfConst* const c = &e[i].c;
            const bool known = wf_const_known(c);
            const bool says = q == 1u ? wf_facts_accepted(c->facts) == WF_ANSWER_YES : (q == 2u ? wf_facts_iso(c->facts) == WF_ANSWER_YES : known);
            const bool skip = e[i].skip || (q == 2u && e[i].gnu);
            skipped += skip ? 1u : 0u;
            yes += !skip && !refused[i] ? 1u : 0u;
            if (!skip && says == refused[i])
            {
                wrong += 1u;
                if (wrong <= 8u)
                {
                    fprintf(stderr, "FAIL [const random]: %s: the engine says %s, clang %s: %s\n", names[q], says ? "yes" : "no", refused[i] ? "no" : "yes", e[i].text);
                }
            }
        }
        printf("  random, %s: %u expressions: %u yes, %u no, %u not compared, %u wrong\n", names[q], count, yes, count - yes - skipped, skipped, wrong);
        // An answer that is always the same shows nothing.
        ok = ok && wrong == 0u && yes != 0u && yes + skipped != count;
    }
    (void)remove(path);
    free(e);
    free(refused);
    return ok;
}

// Runs what the arguments after `--const` say; -1 where they say nothing.
static int wf_const_test_main(int argc, char** argv)
{
    const char* const what = argc > 1 ? argv[1] : "";
    int rc = -1;
    if (strcmp(what, "--const") == 0 && argc == 3)
    {
        const bool started = wf_ct_start();
        const bool addresses = started && wf_ct_addresses();
        const bool forms = started && wf_ct_forms(argv[2]);
        const bool operators = started && wf_ct_operators(argv[2]);
        rc = addresses && forms && operators ? 0 : 1;
    }
    else if (strcmp(what, "--const-random") == 0 && argc == 5)
    {
        rc = wf_ct_start() && wf_ct_random_run(argv[2], (uint32_t)strtoul(argv[3], NULL, 10), strtoull(argv[4], NULL, 10)) ? 0 : 1;
    }
    else if (strcmp(what, "--const-refresh") == 0 && argc == 4)
    {
        rc = wf_ct_start() && wf_ct_refresh(argv[2], argv[3]) ? 0 : 1;
    }
    else if (strcmp(what, "--const-row") == 0 && argc == 6)
    {
        rc = wf_ct_start() && wf_ct_row(argv[2], argv[3], argv[4], argv[5]) ? 0 : 1;
    }
    if (rc >= 0 && strcmp(what, "--const-refresh") != 0)
    {
        printf("wf_const_test: %s\n", rc == 0 ? "pass" : "FAIL");
        wf_engine_destroy(&ct_eng);
    }
    return rc;
}
