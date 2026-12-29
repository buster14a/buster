// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints a C++ unit's tape (compiler/cxx/token.h) and its index (compiler/cxx/state.h) for tests/compiler/cxx/check.c,
// which holds them against clang's tokens and declarations. Included by the driver, app/cxx.c.
//
// --tokens: one line a token, its fields separated by one space:
//
//   name TEXT                 word TEXT (a keyword)
//   punct TEXT                punct TEXT PLACE (a bracket and its partner's place in the tape)
//   int VALUE TYPE            float HEX TYPE (the bytes of its value, as the engine keeps them)
//   char VALUE (one plain char)
//   chars TEXT, string TEXT, number TEXT (as they are spelled)
//   pragma CODE
//
// In TEXT a backslash is doubled and a byte outside 0x20 to 0x7e is \xNN.
//
// --declarations: one line a row, `PLACE KIND FLAGS SCOPE::NAME`. PLACE counts the tokens in front of it, without pragmas and
// from behind its own [[attributes]] and alignas(...), and a typedef's __attribute__((...)), as clang has it. FLAGS is `-` or
// some of t (template), s (specialization), x (explicit instantiation), d (definition) and m (of a member, in the row of its
// class's name). An unnamed scope or name is `?`.

// What goes to standard output. The driver runs before glibc has started (app/cc_start.c), and printing doesn't need
// it.
typedef struct CxxOut CxxOut;
struct CxxOut
{
    uint32_t count;
    bool failed;
    char bytes[1u << 16];
};
static CxxOut cxx_out;

static bool cxx_out_flush(void)
{
    uint32_t done = 0u;
    while (done < cxx_out.count && !cxx_out.failed)
    {
        const long n = wf_sys_write_raw(1, cxx_out.bytes + done, cxx_out.count - done);
        cxx_out.failed = n <= 0 && n != -EINTR;
        done += n > 0 ? (uint32_t)n : 0u;
    }
    cxx_out.count = 0u;
    return !cxx_out.failed;
}

static void cxx_out_byte(char c)
{
    if (cxx_out.count == sizeof(cxx_out.bytes))
    {
        (void)cxx_out_flush();
    }
    cxx_out.bytes[cxx_out.count] = c;
    cxx_out.count += 1u;
}

static void cxx_out_text(const char* text)
{
    for (; *text != '\0'; text += 1)
    {
        cxx_out_byte(*text);
    }
}

// The value in base 10 or 16, with at least that many digits.
static void cxx_out_number(uint64_t value, uint32_t base, uint32_t digits)
{
    char text[24];
    uint32_t n = 0u;
    while (value != 0u || n < digits)
    {
        text[n] = "0123456789abcdef"[value % base];
        value /= base;
        n += 1u;
    }
    while (n != 0u)
    {
        n -= 1u;
        cxx_out_byte(text[n]);
    }
}

static void cxx_print_text(const uint8_t* text, uint64_t n)
{
    for (uint64_t i = 0u; i < n; i += 1u)
    {
        if (text[i] == '\\')
        {
            cxx_out_text("\\\\");
        }
        else if (text[i] >= 0x20u && text[i] < 0x7fu)
        {
            cxx_out_byte((char)text[i]);
        }
        else
        {
            cxx_out_text("\\x");
            cxx_out_number(text[i], 16u, 2u);
        }
    }
}

static const char* cxx_punctuator_text(uint8_t kind)
{
    static const char* const texts[64] = {
        [CXX_TOK_SPACESHIP] = "<=>",  [CXX_TOK_ARROW_STAR] = "->*", [CXX_TOK_LPAREN] = "(",       [CXX_TOK_RPAREN] = ")",      [CXX_TOK_LBRACE] = "{",
        [CXX_TOK_RBRACE] = "}",       [CXX_TOK_LBRACKET] = "[",     [CXX_TOK_RBRACKET] = "]",     [CXX_TOK_SEMI] = ";",        [CXX_TOK_COMMA] = ",",
        [CXX_TOK_COLON] = ":",        [CXX_TOK_QUESTION] = "?",     [CXX_TOK_DOT] = ".",          [CXX_TOK_ARROW] = "->",      [CXX_TOK_COMPL] = "~",
        [CXX_TOK_SCOPE] = "::",       [CXX_TOK_ELLIPSIS] = "...",   [CXX_TOK_DOT_STAR] = ".*",    [CXX_TOK_ASSIGN] = "=",      [CXX_TOK_ADD_ASSIGN] = "+=",
        [CXX_TOK_SUB_ASSIGN] = "-=",  [CXX_TOK_MUL_ASSIGN] = "*=",  [CXX_TOK_DIV_ASSIGN] = "/=",  [CXX_TOK_MOD_ASSIGN] = "%=", [CXX_TOK_AND_ASSIGN] = "&=",
        [CXX_TOK_OR_ASSIGN] = "|=",   [CXX_TOK_XOR_ASSIGN] = "^=",  [CXX_TOK_SHL_ASSIGN] = "<<=", [CXX_TOK_SHR_ASSIGN] = ">>=", [CXX_TOK_LOR] = "||",
        [CXX_TOK_LAND] = "&&",        [CXX_TOK_OR] = "|",           [CXX_TOK_XOR] = "^",          [CXX_TOK_AND] = "&",         [CXX_TOK_EQ] = "==",
        [CXX_TOK_NE] = "!=",          [CXX_TOK_LT] = "<",           [CXX_TOK_LE] = "<=",          [CXX_TOK_GT] = ">",          [CXX_TOK_GE] = ">=",
        [CXX_TOK_SHL] = "<<",         [CXX_TOK_SHR] = ">>",         [CXX_TOK_PLUS] = "+",         [CXX_TOK_MINUS] = "-",       [CXX_TOK_STAR] = "*",
        [CXX_TOK_SLASH] = "/",        [CXX_TOK_PERCENT] = "%",      [CXX_TOK_LNOT] = "!",         [CXX_TOK_DEC] = "--",        [CXX_TOK_INC] = "++",
    };
    return kind < 64u ? texts[kind] : NULL;
}

// A string literal as it is written: its prefix, its text without splices or a raw string's own one, and its suffix.
static void cxx_print_string(const WfEngine* unit_engine, uint32_t quote)
{
    static uint8_t text[1u << 20];
    uint32_t n = wf_pp_str_prefix_cold(unit_engine, quote, text);
    uint32_t body = cxx_raw_spelling(unit_engine, quote, text + n, (uint32_t)sizeof(text) - n - 16u);
    if (body == 0u)
    {
        const uint64_t end = wf_scan_string(unit_engine->src, quote, unit_engine->src_arena_cap);
        body = wf_pp_copy_spliced_cold(unit_engine->src, quote, end, text + n, (uint32_t)sizeof(text) - n - 16u);
    }
    cxx_print_text(text, (uint64_t)n + body);
}

static bool cxx_print_tokens(WfEngine* unit_engine)
{
    const CxxTape* const tape = &unit_engine->cxx.tape;
    bool ok = true;
    for (uint32_t i = 0u; i < tape->count; i += 1u)
    {
        const uint8_t kind = tape->kinds[i];
        const uint32_t datum = tape->data[i];
        if (kind == CXX_TOK_NAME || kind >= CXX_TOK_KW_FIRST)
        {
            cxx_out_text(kind == CXX_TOK_NAME ? "name " : "word ");
            cxx_print_text(wf_ident_ptr(unit_engine, datum), unit_engine->ident_str_len[datum]);
        }
        else if (kind == CXX_TOK_NUMBER)
        {
            static uint8_t text[4096];
            const uint32_t n = (uint32_t)unit_engine->ident_str_len[datum] < sizeof(text) ? (uint32_t)unit_engine->ident_str_len[datum] : (uint32_t)sizeof(text);
            memcpy(text, wf_ident_ptr(unit_engine, datum), n);
            cxx_number_restore(text, n);
            cxx_out_text("number ");
            cxx_print_text(text, n);
        }
        else if (kind == CXX_TOK_INT)
        {
            cxx_out_text("int ");
            cxx_out_number(datum, 10u, 1u);
            cxx_out_text(" int");
        }
        else if (kind == CXX_TOK_INT64)
        {
            const uint32_t type = unit_engine->i64_type[datum];
            const bool wide = (type & BUSTER_WF_TY_SIZE_MASK) == 3u;
            const char* const base = !wide ? "int" : (unit_engine->i64_is_ll[datum] != 0u ? "long long" : "long");
            cxx_out_text("int ");
            cxx_out_number(unit_engine->i64_pool[datum], 10u, 1u);
            cxx_out_text((type & BUSTER_WF_TY_UNSIGNED) != 0u ? " unsigned " : " ");
            cxx_out_text(base);
        }
        else if (kind == CXX_TOK_FLOAT)
        {
            static const char* const types[5] = { "double", "float", "long double", "__float128", "_Float16" };
            const uint8_t type = unit_engine->f64_kind[datum];
            cxx_out_text("float ");
            if (type == WF_FLOAT_LIT_FLOAT128)
            {
                cxx_out_byte('?');
            }
            else
            {
                const bool extended = type == WF_FLOAT_LIT_LONG_DOUBLE;
                cxx_out_number(extended ? unit_engine->f64_ld_hi[datum] : 0u, 16u, extended ? 4u : 0u);
                cxx_out_number(unit_engine->f64_pool[datum], 16u, extended ? 16u : 1u);
            }
            cxx_out_byte(' ');
            cxx_out_text(type < 5u ? types[type] : "double");
        }
        else if (kind == CXX_TOK_CHAR)
        {
            cxx_out_text("char ");
            cxx_out_number(datum, 10u, 1u);
        }
        else if (kind == CXX_TOK_CHAR_SPELLED)
        {
            cxx_out_text("chars ");
            static uint8_t text[4096];
            const uint64_t end = wf_pp_lit_src_end_cold(unit_engine, datum);
            const uint32_t n = wf_pp_copy_spliced_cold(unit_engine->src, datum, end, text, (uint32_t)sizeof(text) - 16u);
            cxx_print_text(text, n);
        }
        else if (kind == CXX_TOK_STRING)
        {
            cxx_out_text("string ");
            cxx_print_string(unit_engine, datum);
        }
        else if (kind == CXX_TOK_PRAGMA)
        {
            cxx_out_text("pragma ");
            cxx_out_number(datum, 10u, 1u);
        }
        else if (kind == CXX_TOK_OUTER_LBRACE || kind == CXX_TOK_OUTER_RBRACE)
        {
            cxx_out_text(kind == CXX_TOK_OUTER_LBRACE ? "punct { " : "punct } ");
            cxx_out_number(datum, 10u, 1u);
        }
        else if (cxx_punctuator_text(kind) != NULL)
        {
            cxx_out_text("punct ");
            cxx_out_text(cxx_punctuator_text(kind));
            if (kind >= CXX_TOK_LPAREN && kind <= CXX_TOK_RBRACKET)
            {
                cxx_out_byte(' ');
                cxx_out_number(datum, 10u, 1u);
            }
        }
        else
        {
            cxx_out_text("unknown ");
            cxx_out_number(kind, 10u, 1u);
            ok = false;
        }
        cxx_out_byte('\n');
    }
    return cxx_out_flush() && ok;
}

static void cxx_print_name(const WfEngine* unit_engine, uint32_t name)
{
    const uint32_t low = name & 0xffu;
    if (name == 0u || name == BUSTER_CXX_NAME_NONE)
    {
        cxx_out_byte('?');
    }
    else if (name >= BUSTER_CXX_NAME_DESTRUCTOR)
    {
        cxx_out_byte('~');
        cxx_print_name(unit_engine, name - BUSTER_CXX_NAME_DESTRUCTOR);
    }
    else if (name >= BUSTER_CXX_NAME_CONVERSION)
    {
        cxx_out_text("operator type");
    }
    else if (name >= BUSTER_CXX_NAME_LITERAL)
    {
        cxx_out_text("operator\"\"");
        cxx_print_name(unit_engine, name - BUSTER_CXX_NAME_LITERAL);
    }
    else if (name >= BUSTER_CXX_NAME_OPERATOR)
    {
        const char* const text = low == CXX_TOK_NEW ? " new" : (low == CXX_TOK_DELETE ? " delete" : (low == CXX_TOK_CO_AWAIT ? " co_await" : (low == CXX_TOK_LPAREN ? "()" : (low == CXX_TOK_LBRACKET ? "[]" : cxx_punctuator_text((uint8_t)low)))));
        cxx_out_text("operator");
        cxx_out_text(text);
        cxx_out_text((name & BUSTER_CXX_NAME_ARRAY) != 0u ? "[]" : "");
    }
    else
    {
        cxx_print_text(wf_ident_ptr(unit_engine, name), unit_engine->ident_str_len[name]);
    }
}

static void cxx_print_scope(const WfEngine* unit_engine, uint32_t scope)
{
    if (scope != 0u)
    {
        cxx_print_scope(unit_engine, unit_engine->cxx.scopes[scope].parent);
        cxx_print_name(unit_engine, unit_engine->cxx.scopes[scope].name);
        cxx_out_text("::");
    }
}

static bool cxx_print_declarations(WfEngine* unit_engine)
{
    static const char* const kinds[CXX_DECL_KINDS] = { "none", "namespace", "namespace-alias", "directive", "using", "type", "class", "enum", "enumerator", "variable", "binding", "function", "concept", "guide", "asm" };
    const CxxUnit* const unit = &unit_engine->cxx;
    const uint8_t* const tape = unit->tape.kinds;
    uint32_t* const before = (uint32_t*)malloc(((size_t)unit->tape.count + 1u) * sizeof(uint32_t)); // tokens but pragmas
    uint32_t tokens = 0u;
    for (uint32_t i = 0u; i <= unit->tape.count && before != NULL; i += 1u)
    {
        before[i] = tokens;
        tokens += tape[i] != CXX_TOK_PRAGMA ? 1u : 0u;
    }
    for (uint32_t i = 1u; i < unit->decl_count && before != NULL; i += 1u)
    {
        const CxxDecl* const d = &unit->decls[i];
        uint32_t token = d->token;
        bool attribute = true;
        while (attribute)
        {
            const bool word = tape[token] == CXX_TOK_ALIGNAS || (tape[token] == CXX_TOK_ATTRIBUTE && d->kind == CXX_DECL_TYPE);
            attribute = word || (tape[token] == CXX_TOK_LBRACKET && tape[token + 1u] == CXX_TOK_LBRACKET);
            token = attribute ? unit->tape.data[token + (word ? 1u : 0u)] + 1u : token;
        }
        char flags[8];
        uint32_t n = 0u;
        static const struct
        {
            uint8_t bit;
            char letter;
        } letters[] = { { BUSTER_CXX_DECL_TEMPLATE, 't' }, { BUSTER_CXX_DECL_SPECIAL, 's' }, { BUSTER_CXX_DECL_INSTANCE, 'x' }, { BUSTER_CXX_DECL_DEFINED, 'd' }, { BUSTER_CXX_DECL_MEMBER, 'm' } };
        for (uint32_t k = 0u; k < (uint32_t)(sizeof(letters) / sizeof(letters[0])); k += 1u)
        {
            flags[n] = letters[k].letter;
            n += (d->flags & letters[k].bit) != 0u ? 1u : 0u;
        }
        flags[n] = '\0';
        cxx_out_number(before[token], 10u, 1u);
        cxx_out_byte(' ');
        cxx_out_text(kinds[d->kind]);
        cxx_out_byte(' ');
        cxx_out_text(n != 0u ? flags : "-");
        cxx_out_byte(' ');
        cxx_print_scope(unit_engine, d->scope);
        cxx_print_name(unit_engine, d->name);
        cxx_out_byte('\n');
    }
    if (unit->index_refused != 0u)
    {
        cxx_out_text("refused ");
        cxx_out_number(unit->index_refused, 10u, 1u);
        cxx_out_text(", the first at ");
        cxx_out_number(before != NULL ? before[unit->index_refused_at] : 0u, 10u, 1u);
        cxx_out_byte('\n');
    }
    const bool ok = before != NULL;
    free(before);
    return cxx_out_flush() && ok;
}
