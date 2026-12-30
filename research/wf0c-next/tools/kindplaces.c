// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Which of the 256 token kinds the engine's quick readers and tables take: this is the engine with a main of its own that asks the functions themselves
// about all kinds, pairs and triples, and prints those that pass. `X>` in front of a pair or triple is one that wf_pair_scan lets through, too, so that no
// other check of the tile stands behind the reader. research/wf0c-next/kinds.md says what of it is right.
//     clang $(./build.sh print-host-flags | tr '\0' ' ') -O1 -fno-strict-aliasing -fsigned-char -w -Isrc -static -o kindplaces research/wf0c-next/tools/kindplaces.c
#define BUSTER_WF_ENABLE_TRACE 0
#define main wf_cc_real_main
#include "../../../src/buster/app/cc.c"
#undef main

static uint8_t kinds[4096] __attribute__((aligned(64)));
static uint32_t datas[4096] __attribute__((aligned(64)));
static uint8_t zeros[4096] __attribute__((aligned(64)));
static WfBind binds[65536];
static uint16_t extras[65536];
static uint32_t tags[65536];
static uint32_t dirty[8192];
static WfTile tile;
static WfEngine engine;

#define T 700u    // a typedef of int
#define NEW 701u  // a name that nothing has
#define TAG 702u  // the tag of a struct
#define LOCAL 703u

static const char* name_of(uint32_t k)
{
    static char text[16][32];
    static uint32_t at;
    static const char* const low[] = {
        [WF_TOK_EOF] = "EOF", [WF_TOK_IDENT] = "name", [WF_TOK_INT] = "1", [WF_TOK_STR] = "\"s\"", [WF_TOK_CHAR] = "'c'", [WF_TOK_INT64] = "1L",
        [WF_TOK_FLOAT] = "1.0", [WF_TOK_LPAREN] = "(", [WF_TOK_RPAREN] = ")", [WF_TOK_LBRACE] = "{", [WF_TOK_RBRACE] = "}", [WF_TOK_LBRACKET] = "[",
        [WF_TOK_RBRACKET] = "]", [WF_TOK_SEMI] = ";", [WF_TOK_COMMA] = ",", [WF_TOK_COLON] = ":", [WF_TOK_QUESTION] = "?", [WF_TOK_DOT] = ".",
        [WF_TOK_ARROW] = "->", [WF_TOK_BITNOT] = "~", [WF_TOK_ASSIGN] = "=", [WF_TOK_ADD_ASSIGN] = "+=", [WF_TOK_SUB_ASSIGN] = "-=",
        [WF_TOK_MUL_ASSIGN] = "*=", [WF_TOK_DIV_ASSIGN] = "/=", [WF_TOK_MOD_ASSIGN] = "%=", [WF_TOK_AND_ASSIGN] = "&=", [WF_TOK_OR_ASSIGN] = "|=",
        [WF_TOK_XOR_ASSIGN] = "^=", [WF_TOK_SHL_ASSIGN] = "<<=", [WF_TOK_SHR_ASSIGN] = ">>=", [WF_TOK_LOR] = "||", [WF_TOK_LAND] = "&&",
        [WF_TOK_BITOR] = "|", [WF_TOK_BITXOR] = "^", [WF_TOK_AMP] = "&", [WF_TOK_EQ] = "==", [WF_TOK_NE] = "!=", [WF_TOK_LT] = "<", [WF_TOK_LE] = "<=",
        [WF_TOK_GT] = ">", [WF_TOK_GE] = ">=", [WF_TOK_SHL] = "<<", [WF_TOK_SHR] = ">>", [WF_TOK_PLUS] = "+", [WF_TOK_MINUS] = "-", [WF_TOK_STAR] = "*",
        [WF_TOK_SLASH] = "/", [WF_TOK_PERCENT] = "%", [WF_TOK_LNOT] = "!", [WF_TOK_DEC] = "--", [WF_TOK_INC] = "++", [WF_TOK_KW_FLOAT128] = "_Float128",
        [WF_TOK_KW_VOID] = "void", [WF_TOK_KW_CHAR] = "char", [WF_TOK_KW_SHORT] = "short", [WF_TOK_KW_INT] = "int", [WF_TOK_KW_LONG] = "long",
        [WF_TOK_KW_UNSIGNED] = "unsigned", [WF_TOK_KW_SIGNED] = "signed", [WF_TOK_KW_STRUCT] = "struct", [WF_TOK_KW_UNION] = "union",
        [WF_TOK_KW_ENUM] = "enum", [WF_TOK_KW_TYPEDEF] = "typedef", [WF_TOK_KW_STATIC] = "static", [WF_TOK_KW_EXTERN] = "extern",
        [WF_TOK_KW_CONST] = "const", [WF_TOK_KW_VOLATILE] = "volatile", [WF_TOK_KW_INLINE] = "inline", [WF_TOK_KW_RESTRICT] = "restrict",
        [WF_TOK_KW_RETURN] = "return", [WF_TOK_KW_IF] = "if", [WF_TOK_KW_ELSE] = "else", [WF_TOK_KW_WHILE] = "while", [WF_TOK_KW_FOR] = "for",
        [WF_TOK_KW_DO] = "do", [WF_TOK_KW_BREAK] = "break", [WF_TOK_KW_CONTINUE] = "continue", [WF_TOK_KW_SWITCH] = "switch", [WF_TOK_KW_CASE] = "case",
        [WF_TOK_KW_DEFAULT] = "default", [WF_TOK_KW_SIZEOF] = "sizeof", [WF_TOK_KW_GOTO] = "goto", [WF_TOK_KW_BOOL] = "_Bool", [WF_TOK_KW_FLOAT] = "float",
        [WF_TOK_KW_DOUBLE] = "double", [WF_TOK_KW_AUTO] = "auto", [WF_TOK_KW_REGISTER] = "register", [WF_TOK_KW_ALIGNOF] = "_Alignof",
        [WF_TOK_KW_GENERIC] = "_Generic", [WF_TOK_KW_STATIC_ASSERT] = "_Static_assert", [WF_TOK_KW_ATTRIBUTE] = "__attribute__",
        [WF_TOK_KW_EXTENSION] = "__extension__", [WF_TOK_KW_ASM] = "asm", [WF_TOK_KW_INT128] = "__int128", [WF_TOK_KW_COMPLEX] = "_Complex",
        [WF_TOK_KW_NORETURN] = "_Noreturn", [WF_TOK_KW_THREAD_LOCAL] = "_Thread_local", [WF_TOK_KW_ALIGNAS] = "_Alignas", [WF_TOK_KW_TYPEOF] = "typeof",
        [WF_TOK_KW_REAL] = "__real__", [WF_TOK_KW_IMAG] = "__imag__",
    };
    const char* result = k < sizeof(low) / sizeof(low[0]) ? low[k] : NULL;
    if (result == NULL)
    {
        at = (at + 1u) % 16u;
        snprintf(text[at], sizeof(text[at]), "%s%u", k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_LAST ? "builtin" : "#", k);
        result = text[at];
    }
    return result;
}

// Whether the pair scan has nothing against the tokens [from, from + n) with the one behind them.
static bool pairs_pass(uint32_t from, uint32_t n)
{
    uint64_t before = 0u;
    const uint64_t in = _bzhi_u64(~UINT64_C(0), n);
    const uint64_t never = wf_pair_scan(_mm512_maskz_loadu_epi8(in, kinds + from), _mm512_maskz_loadu_epi8(in, kinds + from + 1u), &before);
    return (never & in) == 0u;
}

// The kinds in a set, runs of ones without a name as a range.
static void print_set(const char* what, const bool* set)
{
    printf("%s:", what);
    uint32_t count = 0u;
    for (uint32_t k = 0u; k < 256u; k += 1u)
    {
        uint32_t last = k;
        while (set[k] && last < 255u && set[last + 1u] && (last + 1u > WF_TOK_KW_LAST || (k >= WF_TOK_KW_BUILTIN_VA_START && last + 1u <= WF_TOK_KW_LAST)))
        {
            last += 1u;
        }
        if (set[k])
        {
            count += last - k + 1u;
            printf(last == k ? " %s" : " %s..%u", name_of(k), last);
        }
        k = last;
    }
    printf("  (%u)\n", count);
}

// Prints for a test over all kinds which it takes. AT is where the kind stands.
#define KINDS(what, at, test)              \
    do                                     \
    {                                      \
        bool set[256];                     \
        const uint8_t kept = kinds[at];    \
        for (uint32_t k = 0u; k < 256u; k += 1u) \
        {                                  \
            kinds[at] = (uint8_t)k;        \
            set[k] = (test);               \
        }                                  \
        kinds[at] = kept;                  \
        print_set(what, set);              \
    } while (0)

static void put(uint32_t at, uint32_t kind, uint32_t data)
{
    kinds[at] = (uint8_t)kind;
    datas[at] = data;
}

static void clear(void)
{
    memset(kinds, WF_TOK_RBRACE, sizeof(kinds));
    memset(datas, 0, sizeof(datas));
}

// wf_call_plain_args: all pairs in front of each count, and what its users ask behind it.
static void call_args(void)
{
    puts("\n== wf_call_plain_args: the pairs at place 0, with another token behind them, for which it says that the argument is plain");
    clear();
    bool first[256] = { 0 };
    bool behind[2][256] = { 0 };
    uint32_t pairs[2] = { 0 };
    for (uint32_t a = 0u; a < 256u; a += 1u)
    {
        for (uint32_t b = 0u; b < 256u; b += 1u)
        {
            clear();
            put(0u, a, NEW);
            put(1u, b, 0u);
            const uint32_t n = wf_call_plain_args(kinds, 0u);
            if (n != 0u)
            {
                first[a] = true;
                behind[a > 4u][b] = true;
                pairs[n > 0u] += 1u;
            }
        }
    }
    print_set("argument", first);
    print_set("behind it", behind[0]);
    // The end: a list of four with each kind behind the last.
    for (uint32_t count = 1u; count <= 4u; count += 1u)
    {
        clear();
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            put(2u * i, WF_TOK_IDENT, NEW);
            put(2u * i + 1u, WF_TOK_COMMA, 0u);
        }
        put(2u * count, WF_TOK_STAR, 0u);
        char what[64];
        snprintf(what, sizeof(what), "behind argument %u of %u it counts all", count, count);
        KINDS(what, 2u * count - 1u, wf_call_plain_args(kinds, 0u) == count);
    }
    // Every program of four pairs of the kinds that may matter: what it counts against the count by hand.
    static const uint8_t near[] = { WF_TOK_EOF, WF_TOK_IDENT, WF_TOK_INT, WF_TOK_STR, WF_TOK_CHAR, WF_TOK_INT64, WF_TOK_LPAREN, WF_TOK_RPAREN, WF_TOK_COMMA, WF_TOK_PLUS, WF_TOK_KW_INT, 0xffu };
    uint64_t wrong = 0u;
    uint64_t all = 0u;
    const uint32_t n = sizeof(near);
    for (uint64_t w = 0u; w < (uint64_t)n * n * n * n * n * n; w += 1u)
    {
        uint64_t left = w;
        clear();
        for (uint32_t i = 0u; i < 6u; i += 1u, left /= n)
        {
            kinds[i] = near[left % n];
        }
        kinds[6] = WF_TOK_INT;
        kinds[7] = WF_TOK_RPAREN;
        uint32_t count = 0u;
        bool more = true;
        while (more && count < 4u)
        {
            const uint8_t a = kinds[2u * count];
            const uint8_t b = kinds[2u * count + 1u];
            const bool plain = a >= 1u && a <= 4u && (b == WF_TOK_COMMA || b == WF_TOK_RPAREN);
            count += plain ? 1u : 0u;
            more = plain && b == WF_TOK_COMMA;
        }
        all += 1u;
        wrong += wf_call_plain_args(kinds, 0u) != count ? 1u : 0u;
    }
    printf("lists of four over %u kinds: %llu, counted wrong: %llu\n", n, (unsigned long long)all, (unsigned long long)wrong);
}

static void assignment(void)
{
    puts("\n== wf_is_simple_assignment");
    clear();
    put(0u, WF_TOK_IDENT, 0u);
    put(1u, WF_TOK_ASSIGN, 0u);
    put(2u, WF_TOK_IDENT, 0u);
    put(3u, WF_TOK_SEMI, 0u);
    KINDS("token 0", 0u, wf_is_simple_assignment(kinds));
    KINDS("token 1", 1u, wf_is_simple_assignment(kinds));
    KINDS("token 2", 2u, wf_is_simple_assignment(kinds));
    KINDS("token 3", 3u, wf_is_simple_assignment(kinds));
    uint64_t taken = 0u;
    for (uint64_t v = 0u; v <= UINT32_MAX; v += 1u)
    {
        const uint32_t four = (uint32_t)v;
        uint8_t at[4];
        memcpy(at, &four, 4u);
        taken += wf_is_simple_assignment(at) ? 1u : 0u;
    }
    printf("of all 2^32 words it takes %llu\n", (unsigned long long)taken);
}

static void tables(void)
{
    puts("\n== wf_role_lut");
    static const struct
    {
        uint8_t bit;
        const char* name;
    } roles[] = {
        { BUSTER_WF_ROLE_POSTFIX, "POSTFIX" }, { BUSTER_WF_ROLE_STMT_PREV, "STMT_PREV" }, { BUSTER_WF_ROLE_UNARY, "UNARY" }, { BUSTER_WF_ROLE_DECL_KW, "DECL_KW" },
        { BUSTER_WF_ROLE_TYPE_START, "TYPE_START" }, { BUSTER_WF_ROLE_AFTER_TDEF, "AFTER_TDEF" }, { BUSTER_WF_ROLE_DECL_AFTER, "DECL_AFTER" }, { BUSTER_WF_ROLE_QUAL, "QUAL" },
    };
    for (uint32_t r = 0u; r < sizeof(roles) / sizeof(roles[0]); r += 1u)
    {
        KINDS(roles[r].name, 0u, (wf_role_lut[kinds[0]] & roles[r].bit) != 0u);
    }
    puts("\n== wf_op_lut32");
    KINDS("behind `-1`, folded with it", 0u, (int32_t)wf_op_lut32[kinds[0]] >= 0);
    KINDS("an operator or a postfix one", 0u, wf_op_lut32[kinds[0]] != 0u);
    puts("\n== wf_spec_bit, wf_type_qual_of, wf_param_words_of_kind, wf_dm_plain_class");
    KINDS("specifier words (wf_spec_run)", 0u, wf_spec_run(kinds, 1u).count == 1u);
    KINDS("wf_spec_is...: a place in the table", 0u, (uint32_t)kinds[0] - WF_TOK_KW_BASE < 64u && wf_spec_bit[(uint32_t)kinds[0] - WF_TOK_KW_BASE] != 0u);
    KINDS("qualifiers", 0u, wf_type_qual_of(kinds[0]) != 0u);
    KINDS("in parameters read alike", 0u, kinds[0] < 128u && wf_param_words_of_kind[kinds[0]] != 0u);
    KINDS("in the demand pass's plain items", 0u, kinds[0] < 128u && wf_dm_plain_class[kinds[0]] != 0u);
    KINDS("wf_can_start_type (a typedef's name)", 0u, wf_can_start_type(&engine, kinds[0], T));
    KINDS("wf_can_start_type (another name)", 0u, wf_can_start_type(&engine, kinds[0], NEW));
    KINDS("wf_stmt_can_start, by the token before", 0u, wf_stmt_can_start(kinds, 1u));
    KINDS("wf_stmt_follows", 0u, wf_stmt_follows(kinds[0]));
}

// wf_items_read: every item of up to three tokens with each separator, for a name of each sort.
static void items(uint8_t sep, uint8_t stop, bool closed, bool every, const char* what)
{
    printf("\n== wf_items_read, %s: the items of up to four tokens that it takes (name: a typedef first, a new one behind)\n", what);
    uint64_t taken = 0u;
    uint64_t tried = 0u;
    bool alone[4][256] = { 0 };
    bool ends[256] = { 0 };
    char seen[4096][64];
    uint32_t seen_count = 0u;
    for (uint32_t length = 1u; length <= 4u; length += 1u)
    {
            uint32_t near[256];
        uint32_t near_count = 0u;
        for (uint32_t k = 0u; k < 256u; k += 1u)
        {
            if ((length < 4u && (every || k < 160u || k == WF_FS_TAG || k == 255u)) || alone[0][k] || alone[1][k] || alone[2][k] || k == WF_TOK_COMMA || k == WF_TOK_SEMI || k == WF_TOK_RPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_COLON)
            {
                near[near_count] = k;
                near_count += 1u;
            }
        }
        uint64_t strings = 1u;
        for (uint32_t i = 0u; i < length; i += 1u)
        {
            strings *= near_count;
        }
        for (uint64_t w = 0u; w < strings; w += 1u)
        {
            uint64_t left = w;
            uint32_t names = 0u;
            for (uint32_t i = 0u; i < length; i += 1u, left /= near_count)
            {
                const uint32_t k = near[left % near_count];
                const bool after_tag = i != 0u && (kinds[i - 1u] == WF_TOK_KW_STRUCT || kinds[i - 1u] == WF_TOK_KW_UNION);
                const bool typed = i != 0u && names == 0u && kinds[i - 1u] != WF_TOK_KW_CONST;
                put(i, k, k != WF_TOK_IDENT ? 0u : after_tag ? TAG : names == 0u && !typed ? T : NEW);
                names += k == WF_TOK_IDENT ? 1u : 0u;
            }
            put(length, sep, 0u);
            put(length + 1u, WF_TOK_KW_INT, 0u);
            put(length + 2u, WF_TOK_IDENT, NEW);
            put(length + 3u, closed ? WF_TOK_PLUS : stop, 0u);
            WfItems out;
            wf_items_read(&engine, kinds, datas, closed ? length + 3u : 64u, closed, sep, stop, &out);
            tried += 1u;
            // The item is the whole string: one of a shorter one, with a separator in it, was counted there.
            uint32_t inner = 0u;
            for (uint32_t i = 0u; i < length; i += 1u)
            {
                inner += kinds[i] == sep || (!closed && kinds[i] == stop) ? 1u : 0u;
            }
            if (inner == 0u && out.count != 0u)
            {
                taken += 1u;
                for (uint32_t i = 0u; i < length; i += 1u)
                {
                    alone[i][kinds[i]] = true;
                }
                ends[kinds[length - 1u]] = true;
                if (seen_count < 4096u)
                {
                    snprintf(seen[seen_count], sizeof(seen[0]), "%s%s %s %s %s", pairs_pass(0u, length) ? "" : "(pairs) ", length > 0u ? name_of(kinds[0]) : "", length > 1u ? name_of(kinds[1]) : "", length > 2u ? name_of(kinds[2]) : "", length > 3u ? name_of(kinds[3]) : "");
                    seen_count += 1u;
                }
            }
        }
    }
    printf("tried %llu, taken %llu\n", (unsigned long long)tried, (unsigned long long)taken);
    for (uint32_t i = 0u; i < seen_count; i += 1u)
    {
        printf("%s;", seen[i]);
    }
    puts("");
    print_set("first token", alone[0]);
    print_set("second", alone[1]);
    print_set("third", alone[2]);
    print_set("fourth", alone[3]);
    print_set("last", ends);
    // What may stand where the separator is: only it, or the stop.
    put(0u, WF_TOK_KW_INT, 0u);
    put(1u, WF_TOK_IDENT, NEW);
    put(3u, WF_TOK_KW_INT, 0u);
    put(4u, WF_TOK_IDENT, NEW);
    put(5u, sep, 0u);
    WfItems out;
    KINDS("separator behind `int x`", 2u, (wf_items_read(&engine, kinds, datas, closed ? 5u : 64u, closed, sep, stop, &out), out.count != 0u));
}

// wf_enum_run: what stands around a name.
static uint32_t enum_count(uint32_t limit)
{
    binds[NEW] = 0u;
    binds[NEW + 10u] = 0u;
    engine.undo_count = 0u;
    const WfEnumRun run = wf_enum_run(&engine, 0u, limit, 0);
    binds[NEW] = 0u;
    return run.p;
}

static void enumerators(void)
{
    puts("\n== wf_enum_run: how far it reads `x ,` and `x = 1 ,`");
    clear();
    put(0u, WF_TOK_IDENT, NEW);
    put(1u, WF_TOK_COMMA, 0u);
    KINDS("the name", 0u, enum_count(64u) == 2u);
    KINDS("behind it, `x ,`", 1u, enum_count(64u) == 2u);
    put(1u, WF_TOK_ASSIGN, 0u);
    put(2u, WF_TOK_INT, 5u);
    put(3u, WF_TOK_COMMA, 0u);
    KINDS("the name, `x = 1 ,`", 0u, enum_count(64u) != 0u);
    KINDS("the `=`", 1u, enum_count(64u) != 0u);
    KINDS("the value", 2u, enum_count(64u) != 0u);
    KINDS("behind the value", 3u, enum_count(64u) != 0u);
}

// wf_fs_read_phrase: heads of up to three tokens in front of a declared name.
static void phrases(void)
{
    puts("\n== wf_fs_read_phrase: the heads of up to three tokens that it says are ok and typed (name: a typedef of int; `struct name` is one token, tag)");
    bool alone[3][256] = { 0 };
    uint64_t taken = 0u;
    const WfBind type = wf_bind_sym(WF_SYM_TYPEDEF, wf_ty_scalar(2u, false));
    for (uint32_t length = 1u; length <= 3u; length += 1u)
    {
        const uint64_t strings = UINT64_C(1) << (8u * length);
        for (uint64_t w = 0u; w < strings; w += 1u)
        {
            const WfFsPhrase f = wf_fs_read_phrase(w | (UINT64_C(0x16) << (8u * length)), length, type, 0u);
            if (f.ok && f.typed)
            {
                taken += 1u;
                for (uint32_t i = 0u; i < length; i += 1u)
                {
                    alone[i][(w >> (8u * i)) & 0xffu] = true;
                }
                if (length < 3u)
                {
                    printf("%s%s%s;", name_of((uint32_t)w & 0xffu), length > 1u ? " " : "", length > 1u ? name_of((uint32_t)(w >> 8) & 0xffu) : "");
                }
            }
        }
    }
    printf("\ntaken %llu; WF_FS_TAG is %u\n", (unsigned long long)taken, (uint32_t)WF_FS_TAG);
    print_set("first token", alone[0]);
    print_set("second", alone[1]);
    print_set("third", alone[2]);
}

int main(void)
{
    tile.kind = kinds;
    tile.data = datas;
    tile.paren_depth = zeros;
    tile.brace_depth = zeros;
    tile.count = 4096u;
    engine.tile = &tile;
    engine.binds = binds;
    engine.ident_ty_extra = extras;
    engine.tag_struct_id = tags;
    engine.bind_dirty_ids = dirty;
    setvbuf(stdout, NULL, _IONBF, 0);
    binds[T] = wf_bind_sym(WF_SYM_TYPEDEF, wf_ty_scalar(2u, false));
    tags[TAG] = 5u;
    tables();
    call_args();
    assignment();
    enumerators();
    phrases();
    items(WF_TOK_COMMA, WF_TOK_RPAREN, false, true, "a parameter list in the tile");
    items(WF_TOK_COMMA, BUSTER_WF_NO_STOP, true, false, "a kept parameter list");
    items(WF_TOK_SEMI, BUSTER_WF_NO_STOP, false, false, "members");
    return 0;
}
