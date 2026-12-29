// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The encoder corpus's checks (#5525 Opt-10.1), for bake-off B4's encoder arms and the wavefront gates:
//   --verify-enc FILE.wfenc [-o REF.o]  prints a WFENC1 stream as assembly, assembles it with clang, which writes B4's
//                                       reference object, and checks the object against the stream: each function's
//                                       instructions, and what every branch, call, symbol and jump table entry refers to
//   --compare REF CAND                  whether an arm's object holds the reference's code, however it is encoded; REF may
//                                       be assembly (.s), which clang assembles first
//   --decode FILE.o                     whether the checker reads the object, down to every reference
//   --self-test                         pairs of functions that differ in encoding alone, or in what they do
// tests/compiler/opt/objsem.c reads the objects, and docs/commands/wavefront-optimizer.md has the whole corpus.
#define _GNU_SOURCE
#include "objsem.c"

typedef struct WfCtTools WfCtTools;
struct WfCtTools
{
    const char* clang;
    char objdump[4096];
    char readobj[4096];
};

// ---------------------------------------------------------------------------
// WFENC1 as assembly
// ---------------------------------------------------------------------------

typedef struct WfCtOpInfo WfCtOpInfo;
struct WfCtOpInfo
{
    const char* text;
    uint8_t form;
    char reg;
    char rm;
};

static const WfCtOpInfo wf_ct_ops[WF_ENC_OP_COUNT] = {
#define BUSTER_WF_CORPUS_ENC_INFO(name, form, text, reg, rm) { text, WF_ENCF_##form, reg, rm },
    BUSTER_WF_CORPUS_ENC_OPS(BUSTER_WF_CORPUS_ENC_INFO)
#undef BUSTER_WF_CORPUS_ENC_INFO
};

static void wf_ct_print(WfCorpusVec* out, const char* format, ...)
{
    char buf[512];
    va_list args;
    va_start(args, format);
    const int len = vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    char* const dst = len >= 0 && (size_t)len < sizeof(buf) ? (char*)wf_corpus_vec_add(out, (uint32_t)len, 1u) : NULL;
    if (dst != NULL)
    {
        memcpy(dst, buf, (size_t)len);
    }
    else
    {
        out->failed = true;
    }
}

// Writes register R as KIND, one of the operand letters in BUSTER_WF_CORPUS_ENC_OPS, or nothing and false when it is none.
static bool wf_ct_reg(char kind, uint8_t r, uint8_t width, char out[16])
{
    static const char low[8][3] = { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" };
    const uint32_t bytes = kind == 'g' ? width : (uint32_t)(kind - '0');
    bool ok = r < 16u;
    if (kind == 'x')
    {
        ok = r < 32u;
        snprintf(out, 16u, "%%%cmm%u", width == 64u ? 'z' : width == 32u ? 'y' : 'x', r);
    }
    else if (r >= 8u)
    {
        snprintf(out, 16u, "%%r%u%s", r, bytes == 1u ? "b" : bytes == 2u ? "w" : bytes == 4u ? "d" : "");
    }
    else if (bytes == 1u && r < 4u)
    {
        snprintf(out, 16u, "%%%cl", low[r][0]);
    }
    else if (bytes == 1u)
    {
        snprintf(out, 16u, "%%%sl", low[r]);
    }
    else
    {
        snprintf(out, 16u, "%%%s%s", bytes == 8u ? "r" : bytes == 4u ? "e" : "", low[r]);
    }
    return ok;
}

// The name of what IN's imm refers to, for its line or, as REF, in tests/compiler/opt/objsem.c's notation.
static void wf_ct_sym(const WfCorpusEnc* e, uint32_t sym, char out[320])
{
    const WfCorpusEncSym* const s = &e->syms[sym < e->hdr->sym_count ? sym : 0u];
    snprintf(out, 320u, "%.*s", (int)(s->name_len < 300u ? s->name_len : 300u), e->str + s->name_off);
}

// Appends IN's line; false when a field means nothing for its op.
static bool wf_ct_print_insn(const WfCorpusEnc* e, const WfCorpusEncInsn* in, WfCorpusVec* out)
{
    static const char cc[16][3] = { "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g" };
    bool ok = in->op < WF_ENC_OP_COUNT;
    const WfCtOpInfo info = wf_ct_ops[ok ? in->op : 0u];
    const bool mem = (in->flags & BUSTER_WF_CORPUS_ENC_F_MEM) != 0u;
    const bool store = (in->flags & BUSTER_WF_CORPUS_ENC_F_STORE) != 0u;
    const bool rip = (in->flags & BUSTER_WF_CORPUS_ENC_F_RIP) != 0u;
    const bool has_imm = (in->flags & BUSTER_WF_CORPUS_ENC_F_IMM) != 0u;
    char mnemonic[32];
    size_t n = 0u;
    for (const char* t = info.text; *t != '\0' && n + 4u < sizeof(mnemonic); t += 1)
    {
        const char* part = "";
        if (*t != '%')
        {
            mnemonic[n] = *t;
            n += 1u;
        }
        else
        {
            t += 1;
            part = *t == 'w' ? (in->width == 1u ? "b" : in->width == 2u ? "w" : in->width == 4u ? "l" : in->width == 8u ? "q" : NULL)
                   : *t == 'x' ? (in->width == 4u ? "l" : in->width == 8u ? "q" : NULL)
                   : *t == 's' ? (in->width == 4u ? "ss" : in->width == 8u ? "sd" : NULL)
                               : cc[in->cc_scale & 15u];
            ok = ok && part != NULL;
            n += (size_t)snprintf(mnemonic + n, sizeof(mnemonic) - n, "%s", part != NULL ? part : "?");
        }
    }
    mnemonic[n] = '\0';

    char reg[16] = "";
    char vvvv[16] = "";
    char rm[400] = "";
    char sym[320];
    const uint8_t form = info.form;
    const bool one_reg = form == WF_ENCF_UNARY || form == WF_ENCF_ABS64 || form == WF_ENCF_BLS || has_imm;
    if (info.reg != '-' && !one_reg)
    {
        ok = wf_ct_reg(info.reg, in->reg, in->width, reg) && ok;
    }
    if (form == WF_ENCF_VVVV || form == WF_ENCF_SHIFTX || form == WF_ENCF_BLS || form == WF_ENCF_VRM_IMM)
    {
        ok = wf_ct_reg(info.reg, in->vvvv, in->width, vvvv) && ok;
    }
    if (rip && mem)
    {
        ok = ok && !has_imm && form != WF_ENCF_RM_IMM && form != WF_ENCF_VRM_IMM;
        wf_ct_sym(e, (uint32_t)in->imm, sym);
        if ((in->flags & BUSTER_WF_CORPUS_ENC_F_LABEL) != 0u)
        {
            ok = ok && (uint32_t)in->imm < e->hdr->label_count;
            snprintf(rm, sizeof(rm), ".L%u+%d(%%rip)", (uint32_t)in->imm, in->disp);
        }
        else
        {
            ok = ok && (uint32_t)in->imm < e->hdr->sym_count;
            snprintf(rm, sizeof(rm), "\"%s\"+%d(%%rip)", sym, in->disp);
        }
    }
    else if (mem)
    {
        char base[16] = "";
        char index[16] = "";
        ok = (in->rm == BUSTER_WF_CORPUS_REG_NONE || wf_ct_reg('8', in->rm, 8u, base)) && ok;
        const bool indexed = in->index != BUSTER_WF_CORPUS_REG_NONE;
        ok = (!indexed || (in->index != 4u && wf_ct_reg('8', in->index, 8u, index))) && ok;
        const int32_t scale = 1 << ((in->cc_scale >> 4) & 3u);
        snprintf(rm, sizeof(rm), indexed ? "%d(%s,%s,%d)" : "%d(%s)", in->disp, base, index, scale);
    }
    else if (info.rm != '-')
    {
        ok = wf_ct_reg(info.rm, in->rm, in->width, rm) && ok;
    }

    // A constant is written at its width, as the assembler wants it.
    const int64_t imm = in->width == 1u ? (int64_t)(int8_t)in->imm : in->width == 2u ? (int64_t)(int16_t)in->imm : in->imm;
    if (form == WF_ENCF_LABEL)
    {
        wf_ct_print(out, ".L%u:\n", (uint32_t)in->imm);
    }
    else if (form == WF_ENCF_PLAIN)
    {
        wf_ct_print(out, "%s\n", mnemonic);
    }
    else if (form == WF_ENCF_RM && has_imm)
    {
        wf_ct_print(out, "%s $%lld, %s\n", mnemonic, (long long)imm, rm);
    }
    else if (form == WF_ENCF_RM)
    {
        wf_ct_print(out, "%s %s, %s\n", mnemonic, store ? reg : rm, store ? rm : reg);
    }
    else if (form == WF_ENCF_RM_IMM)
    {
        wf_ct_print(out, "%s $%d, %s, %s\n", mnemonic, in->imm, store ? reg : rm, store ? rm : reg);
    }
    else if (form == WF_ENCF_UNARY)
    {
        wf_ct_print(out, "%s%s%s\n", mnemonic, mnemonic[n - 1u] == '*' ? "" : " ", rm);
    }
    else if (form == WF_ENCF_VVVV && has_imm)
    {
        wf_ct_print(out, "%s $%d, %s, %s\n", mnemonic, in->imm, rm, vvvv);
    }
    else if (form == WF_ENCF_VVVV)
    {
        wf_ct_print(out, "%s %s, %s, %s\n", mnemonic, rm, vvvv, reg);
    }
    else if (form == WF_ENCF_SHIFTX)
    {
        wf_ct_print(out, "%s %s, %s, %s\n", mnemonic, vvvv, rm, reg);
    }
    else if (form == WF_ENCF_BLS)
    {
        wf_ct_print(out, "%s %s, %s\n", mnemonic, rm, vvvv);
    }
    else if (form == WF_ENCF_VRM_IMM)
    {
        wf_ct_print(out, "%s $%d, %s, %s, %s\n", mnemonic, in->imm, rm, vvvv, reg);
    }
    else if (form == WF_ENCF_BRANCH)
    {
        ok = ok && (uint32_t)in->imm < e->hdr->label_count;
        wf_ct_print(out, "%s .L%u\n", mnemonic, (uint32_t)in->imm);
    }
    else if (form == WF_ENCF_CALL)
    {
        ok = ok && (uint32_t)in->imm < e->hdr->sym_count;
        wf_ct_sym(e, (uint32_t)in->imm, sym);
        wf_ct_print(out, "%s \"%s\"\n", mnemonic, sym);
    }
    else if (form == WF_ENCF_TABLE)
    {
        ok = (uint32_t)in->imm < e->hdr->table_count && wf_ct_reg('8', in->index, 8u, reg) && ok;
        wf_ct_print(out, "%s.T%u+%d(,%s,8)\n", mnemonic, (uint32_t)in->imm, in->disp, reg);
    }
    else
    {
        wf_ct_print(out, "%s $0x%llx, %s\n", mnemonic, (unsigned long long)(((uint64_t)(uint32_t)in->imm << 32) | (uint32_t)in->disp), rm);
    }
    return ok;
}

// The whole unit; NULL, and WHY, when an instruction makes no sense.
static char* wf_ct_print_enc(const WfCorpusEnc* e, char* why, size_t cap)
{
    WfCorpusVec out = { 0 };
    char name[320];
    bool ok = true;
    const WfCorpusEncInsn* in = e->insns;
    wf_ct_print(&out, ".text\n");
    for (uint32_t f = 0u; f < e->hdr->func_count && ok; f += 1u)
    {
        wf_ct_sym(e, e->funcs[f].sym_idx, name);
        wf_ct_print(&out, "%s\"%s\"\n", e->syms[e->funcs[f].sym_idx].is_global != 0u ? ".globl " : ".local ", name);
        wf_ct_print(&out, ".type \"%s\", @function\n\"%s\":\n", name, name);
        for (uint32_t i = 0u; i < e->funcs[f].insn_count && ok; i += 1u)
        {
            ok = wf_ct_print_insn(e, &in[i], &out);
            if (!ok)
            {
                snprintf(why, cap, "'%s': instruction %u, op %u, is not valid", name, i, in[i].op);
            }
        }
        wf_ct_print(&out, ".size \"%s\", .-\"%s\"\n", name, name);
        in += e->funcs[f].insn_count;
    }
    wf_ct_print(&out, ".section .rodata, \"a\"\n.p2align 3\n");
    for (uint32_t t = 0u; t < e->hdr->table_count && ok; t += 1u)
    {
        wf_ct_print(&out, ".T%u:\n", t);
        for (uint32_t i = 0u; i < e->tables[t].entry_count; i += 1u)
        {
            wf_ct_print(&out, ".quad .L%u\n", e->entries[e->tables[t].entry_first + i]);
        }
    }
    wf_ct_print(&out, ".section .note.GNU-stack, \"\"\n");
    if (ok && (out.failed || wf_corpus_vec_add(&out, 1u, 1u) == NULL))
    {
        snprintf(why, cap, "out of memory");
        ok = false;
    }
    if (!ok)
    {
        free(out.data);
        out.data = NULL;
    }
    return (char*)out.data;
}

static bool wf_ct_assemble(const WfCtTools* tools, const char* text, const char* object)
{
    char* const argv[] = { (char*)tools->clang, "--target=x86_64-unknown-linux-gnu", "-c", "-x", "assembler", "-", "-o", (char*)object, NULL };
    char* const printed = wf_obj_run(argv, text, strlen(text));
    free(printed);
    return printed != NULL;
}

// ---------------------------------------------------------------------------
// The checks
// ---------------------------------------------------------------------------

static const WfObjFunc* wf_ct_find(const WfObj* o, const char* name)
{
    const WfObjFunc key = { .name = name };
    const WfObjFunc* const funcs = (const WfObjFunc*)o->funcs.data;
    uint32_t lo = 0u;
    uint32_t hi = o->funcs.count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        lo = wf_obj_by_name(&funcs[mid], &key) < 0 ? mid + 1u : lo;
        hi = wf_obj_by_name(&funcs[mid], &key) < 0 ? hi : mid;
    }
    return lo < o->funcs.count && strcmp(funcs[lo].name, name) == 0 ? &funcs[lo] : NULL;
}

// Whether O, assembled from E, has E's functions with one line for each instruction, naming what the instruction refers to.
static bool wf_ct_check_enc(const WfCorpusEnc* e, const WfObj* o, char* why, size_t cap)
{
    const uint32_t labels = e->hdr->label_count;
    // Where each label is: its function in the high half, an ordinal in the low.
    uint64_t* const at = (uint64_t*)malloc(((size_t)labels + 1u) * sizeof(*at));
    bool ok = at != NULL && e->hdr->func_count == o->funcs.count;
    snprintf(why, cap, "%u functions, not the stream's %u", o->funcs.count, e->hdr->func_count);
    if (at != NULL)
    {
        memset(at, 0xff, ((size_t)labels + 1u) * sizeof(*at));
    }
    const WfCorpusEncInsn* in = e->insns;
    for (uint32_t f = 0u; f < e->hdr->func_count && ok; f += 1u)
    {
        uint32_t ordinal = 0u;
        for (uint32_t i = 0u; i < e->funcs[f].insn_count && ok; i += 1u)
        {
            if (in[i].op == WF_ENC_LABEL)
            {
                ok = (uint32_t)in[i].imm < labels && at[(uint32_t)in[i].imm] == UINT64_MAX;
                snprintf(why, cap, "label %u is out of range or placed twice", (uint32_t)in[i].imm);
                at[ok ? (uint32_t)in[i].imm : labels] = ((uint64_t)f << 32) | ordinal;
            }
            else
            {
                ordinal += 1u;
            }
        }
        in += e->funcs[f].insn_count;
    }
    in = e->insns;
    for (uint32_t f = 0u; f < e->hdr->func_count && ok; f += 1u)
    {
        char name[320];
        wf_ct_sym(e, e->funcs[f].sym_idx, name);
        const WfObjFunc* const func = wf_ct_find(o, name);
        const char* line = func != NULL ? (const char*)o->text.data + func->text_at : "";
        for (uint32_t i = 0u; i < e->funcs[f].insn_count && ok; i += 1u)
        {
            const uint8_t form = wf_ct_ops[in[i].op].form;
            const bool rip = (in[i].flags & BUSTER_WF_CORPUS_ENC_F_RIP) != 0u;
            const bool label = form == WF_ENCF_BRANCH || (rip && (in[i].flags & BUSTER_WF_CORPUS_ENC_F_LABEL) != 0u);
            if (form != WF_ENCF_LABEL)
            {
                char want[400] = "";
                char sym[320];
                if (label)
                {
                    ok = at[(uint32_t)in[i].imm] >> 32 == f;
                    snprintf(want, sizeof(want), "{R_X86_64_PC32 %s@%u}", name, (uint32_t)at[(uint32_t)in[i].imm]);
                }
                else if (form == WF_ENCF_CALL || rip)
                {
                    wf_ct_sym(e, (uint32_t)in[i].imm, sym);
                    const bool here = e->syms[(uint32_t)in[i].imm].is_global == 0u && wf_ct_find(o, sym) != NULL;
                    snprintf(want, sizeof(want), here ? "{R_X86_64_PC32 %s@0}" : form == WF_ENCF_CALL ? "{R_X86_64_PLT32 %s+0}" : "{R_X86_64_PC32 %s+%d}",
                             sym, in[i].disp);
                }
                const size_t len = strcspn(line, "\n");
                const char* const found = strstr(line, want);
                ok = ok && len != 0u && found != NULL && found <= line + len;
                snprintf(why, cap, "'%s', record %u: '%.*s' does not refer to %s", name, i, (int)(len < 200u ? len : 200u), line, want);
                line += len + (line[len] == '\n' ? 1u : 0u);
            }
        }
        if (ok && *line != '\0')
        {
            snprintf(why, cap, "'%s' has more instructions than the stream", name);
            ok = false;
        }
        in += e->funcs[f].insn_count;
    }
    // The jump tables, one after the other from the start of .rodata.
    const char* line = o->text.data != NULL ? strstr((const char*)o->text.data + o->data_text_at, ".rodata+") : NULL;
    line = line != NULL ? line : "";
    for (uint32_t i = 0u; i < e->hdr->entry_count && ok; i += 1u)
    {
        char name[320];
        char want[400];
        const uint64_t place = e->entries[i] < labels ? at[e->entries[i]] : UINT64_MAX;
        ok = place != UINT64_MAX;
        wf_ct_sym(e, e->funcs[ok ? place >> 32 : 0u].sym_idx, name);
        snprintf(want, sizeof(want), ".rodata+%08llx {R_X86_64_64 %s@%u}\n", (unsigned long long)i * 8u, name, (uint32_t)place);
        ok = ok && strncmp(line, want, strlen(want)) == 0;
        snprintf(why, cap, "table entry %u: '%.*s' is not %.300s", i, (int)strcspn(line, "\n"), line, want);
        line += strcspn(line, "\n") + 1u;
    }
    free(at);
    return ok;
}

static bool wf_ct_verify_enc(const WfCtTools* tools, const char* path, const char* object, bool quiet)
{
    char why[1024] = "";
    const char* reason = NULL;
    char temp[] = "/tmp/wf_corpus_XXXXXX";
    const int fd = object == NULL ? mkstemp(temp) : -1;
    const char* const out = object != NULL ? object : temp;
    WfCorpusEnc e;
    WfObj o;
    memset(&o, 0, sizeof(o));
    bool ok = wf_corpus_enc_load(path, &e, &reason);
    if (!ok)
    {
        snprintf(why, sizeof(why), "%s", reason);
    }
    else
    {
        char* const text = wf_ct_print_enc(&e, why, sizeof(why));
        ok = text != NULL && wf_ct_assemble(tools, text, out);
        if (text != NULL && !ok)
        {
            snprintf(why, sizeof(why), "clang does not assemble it");
        }
        free(text);
        if (ok)
        {
            ok = wf_obj_load(&o, out, tools->objdump, tools->readobj);
            snprintf(why, sizeof(why), "%s", o.error);
            ok = ok && wf_ct_check_enc(&e, &o, why, sizeof(why));
        }
        if (ok && !quiet)
        {
            uint32_t count = 0u;
            for (uint32_t i = 0u; i < o.funcs.count; i += 1u)
            {
                count += ((const WfObjFunc*)o.funcs.data)[i].insn_count;
            }
            printf("%s: %u functions, %u instructions, %u branches and calls, %u relocations, %u table entries: assembled to %llu bytes "
                   "of .text and decoded back\n",
                   path, o.funcs.count, count, o.branches, o.text_relocs, e.hdr->entry_count,
                   (unsigned long long)o.sections[o.text_section].sh_size);
        }
    }
    if (!ok)
    {
        fprintf(stderr, "wf_opt_corpus_test: --verify-enc %s: %s\n", path, why);
    }
    wf_obj_free(&o);
    free(e.raw);
    if (fd >= 0)
    {
        (void)close(fd);
        (void)unlink(temp);
    }
    return ok;
}

static bool wf_ct_decode(const WfCtTools* tools, const char* path, bool quiet)
{
    WfObj o;
    const bool ok = wf_obj_load(&o, path, tools->objdump, tools->readobj);
    if (!ok)
    {
        fprintf(stderr, "wf_opt_corpus_test: --decode %s: %s\n", path, o.error);
    }
    else if (!quiet)
    {
        uint32_t count = 0u;
        for (uint32_t i = 0u; i < o.funcs.count; i += 1u)
        {
            count += ((const WfObjFunc*)o.funcs.data)[i].insn_count;
        }
        printf("%s: %u functions, %u instructions, %u branches and calls, %u relocations, %u jump tables, %u references from data\n", path,
               o.funcs.count, count, o.branches, o.text_relocs, o.tables.count, o.data_refs);
    }
    wf_obj_free(&o);
    return ok;
}

static bool wf_ct_compare(const WfCtTools* tools, const char* ref, const char* cand, bool quiet)
{
    char why[1024] = "";
    char temp[] = "/tmp/wf_corpus_XXXXXX";
    const size_t len = strlen(ref);
    const bool assembly = len > 2u && strcmp(ref + len - 2u, ".s") == 0;
    const int fd = assembly ? mkstemp(temp) : -1;
    WfObj a;
    WfObj b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    bool ok = true;
    if (assembly)
    {
        uint64_t bytes = 0u;
        char* const text = (char*)wf_corpus_read_file(ref, &bytes);
        ok = text != NULL && wf_ct_assemble(tools, text, temp);
        snprintf(why, sizeof(why), "clang does not assemble %s", ref);
        free(text);
    }
    if (ok)
    {
        ok = wf_obj_load(&a, assembly ? temp : ref, tools->objdump, tools->readobj);
        snprintf(why, sizeof(why), "%s: %s", ref, a.error);
    }
    if (ok)
    {
        ok = wf_obj_load(&b, cand, tools->objdump, tools->readobj);
        snprintf(why, sizeof(why), "%s: %s", cand, b.error);
    }
    if (ok)
    {
        ok = wf_obj_same(&a, &b, why, sizeof(why));
    }
    if (ok && !quiet)
    {
        printf("%s and %s hold the same %u functions, in %llu and %llu bytes of .text\n", ref, cand, a.funcs.count,
               (unsigned long long)a.sections[a.text_section].sh_size, (unsigned long long)b.sections[b.text_section].sh_size);
    }
    if (!ok)
    {
        fprintf(stderr, "wf_opt_corpus_test: --compare: %s\n", why);
    }
    wf_obj_free(&a);
    wf_obj_free(&b);
    if (fd >= 0)
    {
        (void)close(fd);
        (void)unlink(temp);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Self-test
// ---------------------------------------------------------------------------

// Two bodies of one function, and whether they are the same code. "%" is the case's number, for labels.
typedef struct WfCtCase WfCtCase;
struct WfCtCase
{
    const char* name;
    bool same;
    const char* a;
    const char* b;
};

static const WfCtCase wf_ct_cases[] = {
    { "imm8_imm32", true, "addl $1, %eax", ".byte 0x81, 0xc0, 1, 0, 0, 0" },
    { "other_constant", false, "addl $1, %eax", "addl $2, %eax" },
    { "disp8_disp32", true, "movl 8(%rax), %ecx", "{disp32} movl 8(%rax), %ecx" },
    { "shift_by_one", true, ".byte 0xd1, 0x24, 0x88", ".byte 0xc1, 0x24, 0x88, 1" },
    { "constant_to_rax", true, "movq $5, %rax\nmovabsq $-1, %r8", "movl $5, %eax\nmovq $-1, %r8" },
    { "constant_sign", false, "movq $-1, %rax", "movl $-1, %eax" },
    { "load_store_form", true, ".byte 0x48, 0x89, 0xc3", ".byte 0x48, 0x8b, 0xd8" },
    { "evex_vex", true, "{evex} vmovups %xmm0, (%rax)", "vmovups %xmm0, (%rax)" },
    { "evex_lane_size", true, "vpandd %ymm1, %ymm2, %ymm3\nvpxorq 1024(%rax), %ymm2, %ymm3\nvmovdqu8 (%rax), %ymm1\nvextracti32x4 $1, %ymm1, %xmm2",
      "vpand %ymm1, %ymm2, %ymm3\nvpxor 1024(%rax), %ymm2, %ymm3\nvmovdqu (%rax), %ymm1\nvextracti128 $1, %ymm1, %xmm2" },
    { "evex_register_move", true, "vmovdqu16 %ymm1, %ymm2", "vmovdqa %ymm1, %ymm2" },
    { "evex_masked_lanes", false, "vpandd %ymm1, %ymm2, %ymm3 {%k1}", "vpandq %ymm1, %ymm2, %ymm3 {%k1}" },
    { "evex_repeated_lanes", false, "vpandd (%rax){1to8}, %ymm2, %ymm3", "vpandq (%rax){1to4}, %ymm2, %ymm3" },
    { "evex_aligned_load", false, "vmovdqa32 (%rax), %ymm1", "vmovdqu32 (%rax), %ymm1" },
    { "evex_aligned_absolute_load", false, "vmovdqa32 0x1000, %ymm1", "vmovdqu32 0x1000, %ymm1" },
    { "vex_aligned_absolute_load", false, "vmovdqa 0x1000, %xmm1", "vmovdqu 0x1000, %xmm1" },
    { "vex_aligned_absolute_store", false, "vmovdqa %ymm1, 0x1000", "vmovdqu %ymm1, 0x1000" },
    { "evex_absolute_lane_size", true, "vmovdqu8 0x1000, %ymm1", "vmovdqu 0x1000, %ymm1" },
    { "evex_other_lanes", false, "vpaddd %ymm1, %ymm2, %ymm3", "vpaddq %ymm1, %ymm2, %ymm3" },
    { "xor_sets_flags", false, "cmpl $0, %edi\nxorl %eax, %eax\nje 1f\nnegl %eax\n1:", "cmpl $0, %edi\nmovl $0, %eax\nje 1f\nnegl %eax\n1:" },
    { "padding", true, "je 1f\nnegl %eax\n1: retq", "{disp32} je 1f\nnegl %eax\n.p2align 5\n1: retq" },
    { "xchg_order", true, "xchgq %rcx, %rax\nxchgq %rdx, %rsi", ".byte 0x48, 0x87, 0xc1\nxchgq %rsi, %rdx" },
    { "xchg_other_register", false, "xchgq %rcx, %rax", "xchgq %rdx, %rax" },
    { "xchg_is_no_padding", false, "negl %eax", ".byte 0x87, 0xc0\nnegl %eax" },
    { "lock", false, "lock xaddl %eax, (%rdi)", "xaddl %eax, (%rdi)" },
    { "branch_target", false, "je 1f\nnegl %eax\n1: negl %ecx\n2:", "je 2f\nnegl %eax\n1: negl %ecx\n2:" },
    { "condition", false, "je 1f\nnegl %eax\n1:", "jne 1f\nnegl %eax\n1:" },
    { "backward_branch", true, "1: addl $1, %eax\njmp 1b", "1: .byte 0x81, 0xc0, 1, 0, 0, 0\n{disp32} jmp 1b" },
    { "reloc_moves", true, "addl $1, %eax\nleaq sym(%rip), %rax", ".byte 0x81, 0xc0, 1, 0, 0, 0\nleaq sym(%rip), %rax" },
    { "reloc_addend", false, "leaq sym(%rip), %rax", "leaq sym+4(%rip), %rax" },
    { "reloc_symbol", false, "movl sym(%rip), %eax", "movl sym2(%rip), %eax" },
    { "reloc_kind", false, "movq sym@GOTPCREL(%rip), %rax", "movq sym(%rip), %rax" },
    // The relocated field is before a constant, whose size the addend must count.
    { "reloc_then_constant", true, "cmpl $1, sym(%rip)", ".byte 0x81, 0x3d, 0, 0, 0, 0, 1, 0, 0, 0\n.reloc .-8, R_X86_64_PC32, sym-8" },
    { "reloc_stale_addend", false, "cmpl $1, sym(%rip)", ".byte 0x83, 0x3d, 0, 0, 0, 0, 1\n.reloc .-5, R_X86_64_PC32, sym-8" },
    // References inside .text, resolved, or through the section's or a local function's symbol.
    { "lea_of_label", true, "leaq 1f(%rip), %rax\naddl $1, %eax\n1:", "leaq 1f(%rip), %rax\n.byte 0x81, 0xc0, 1, 0, 0, 0\n1:" },
    { "lea_stale", false, "leaq 6(%rip), %rax\n.byte 0x81, 0xc0, 1, 0, 0, 0\nmovl 8(%rax), %ecx\nnegl %edx",
      "leaq 6(%rip), %rax\naddl $1, %eax\nmovl 8(%rax), %ecx\nnegl %edx" },
    { "local_call", true, "callq local", ".byte 0xe8\n.reloc ., R_X86_64_PLT32, local-4\n.long 0" },
    { "local_address", true, "movq $local, %rax", ".byte 0x48, 0xc7, 0xc0\n.reloc ., R_X86_64_32S, .text\n.long 0" },
    { "text_table", true, "addl $1, %eax\n1: retq\n.section .data.t%, \"aw\"\n.quad 1b\n.text",
      ".byte 0x81, 0xc0, 1, 0, 0, 0\n1: retq\n.section .data.t%, \"aw\"\n.quad 1b\n.text" },
    // The -O0 lowerer's jump table, whose entries count from their own ends.
    { "inline_table", true,
      "cmpl $1, %eax\nja 3f\nleaq 9f+4(%rip), %r11\nleaq (%r11,%rax,4), %r11\nmovslq -4(%r11), %rax\naddq %r11, %rax\njmpq *%rax\n"
      "9: .long 1f-(.+4), 2f-(.+4)\n1: addl $1, %eax\n2: addl $2, %eax\n3:",
      "cmpl $1, %eax\nja 3f\nleaq 9f+4(%rip), %r11\nleaq (%r11,%rax,4), %r11\nmovslq -4(%r11), %rax\naddq %r11, %rax\njmpq *%rax\n"
      "9: .long 1f-(.+4), 2f-(.+4)\n1: .byte 0x81, 0xc0, 1, 0, 0, 0\n2: addl $2, %eax\n3:" },
    { "inline_table_entry", false,
      "cmpl $1, %eax\nja 3f\nleaq 9f+4(%rip), %r11\nleaq (%r11,%rax,4), %r11\nmovslq -4(%r11), %rax\naddq %r11, %rax\njmpq *%rax\n"
      "9: .long 1f-(.+4), 2f-(.+4)\n1: addl $1, %eax\n2: addl $2, %eax\n3:",
      "cmpl $1, %eax\nja 3f\nleaq 9f+4(%rip), %r11\nleaq (%r11,%rax,4), %r11\nmovslq -4(%r11), %rax\naddq %r11, %rax\njmpq *%rax\n"
      "9: .long 1f-(.+4), 1f-(.+4)\n1: addl $1, %eax\n2: addl $2, %eax\n3:" },
};
static const uint32_t wf_ct_case_count = (uint32_t)(sizeof(wf_ct_cases) / sizeof(wf_ct_cases[0]));

// What may follow one function, two ways that must not compare equal.
static const char* const wf_ct_data[][3] = {
    { "a pointer to another instruction", ".data\n.quad 1b", ".data\n.quad 2b" },
    { "a constant with another value", ".section .rodata\n.long 1", ".section .rodata\n.long 2" },
    { "a larger zeroed object", ".bss\n.zero 8", ".bss\n.zero 16" },
    { "a symbol at another place", ".data\n.globl g\ng: .quad 0, 0", ".data\n.globl g\n.quad 0\ng: .quad 0" },
    { "a hidden function", "", ".hidden f" },
};

// Units that cannot be read: each must fail to load.
static const char* const wf_ct_unreadable[][2] = {
    { "an undecodable byte", ".byte 0x06\nretq" },
    { "a branch into an instruction", "jmp .+3\nmovl $1, %eax\nretq" },
    { "a reference past the function", "leaq 100(%rip), %rax\nretq" },
};

// The cases' functions, each with its A or B body and a return, after the symbols that they name.
static char* wf_ct_unit(bool b)
{
    WfCorpusVec out = { 0 };
    wf_ct_print(&out, ".text\n.local local\n.type local, @function\nlocal: retq\n.size local, .-local\n");
    for (uint32_t i = 0u; i < wf_ct_case_count; i += 1u)
    {
        const WfCtCase* const c = &wf_ct_cases[i];
        wf_ct_print(&out, ".globl %s\n.type %s, @function\n%s:\n", c->name, c->name, c->name);
        for (const char* p = b ? c->b : c->a; *p != '\0'; p += 1)
        {
            // Registers keep their "%": the case number stands where a digit or name would not follow one.
            const bool number = *p == '%' && (p[1] == ',' || p[1] == '\n');
            wf_ct_print(&out, number ? "%u" : "%c", number ? i : (uint32_t)(uint8_t)*p);
        }
        wf_ct_print(&out, "\nretq\n.size %s, .-%s\n", c->name, c->name);
    }
    return wf_corpus_vec_add(&out, 1u, 1u) != NULL ? (char*)out.data : NULL;
}

static bool wf_ct_self_test(const WfCtTools* tools, bool quiet)
{
    char temp[] = "/tmp/wf_corpus_XXXXXX";
    const int fd = mkstemp(temp);
    bool ok = fd >= 0 && wf_corpus_crc32c(0u, "123456789", 9u) == UINT32_C(0xe3069283);
    WfObj o[2];
    memset(o, 0, sizeof(o));
    for (uint32_t i = 0u; i < 2u && ok; i += 1u)
    {
        char* const text = wf_ct_unit(i == 1u);
        ok = text != NULL && wf_ct_assemble(tools, text, temp) && wf_obj_load(&o[i], temp, tools->objdump, tools->readobj);
        if (!ok)
        {
            fprintf(stderr, "wf_opt_corpus_test: self-test unit %u: %s\n", i, o[i].error);
        }
        free(text);
    }
    for (uint32_t i = 0u; i < wf_ct_case_count && ok; i += 1u)
    {
        const WfCtCase* const c = &wf_ct_cases[i];
        char why[1024] = "the bodies compare equal";
        const WfObjFunc* const a = wf_ct_find(&o[0], c->name);
        const WfObjFunc* const b = wf_ct_find(&o[1], c->name);
        const bool same = a != NULL && b != NULL &&
                          wf_obj_same_text(c->name, (const char*)o[0].text.data + a->text_at, (const char*)o[1].text.data + b->text_at, why, sizeof(why));
        if (same != c->same)
        {
            fprintf(stderr, "wf_opt_corpus_test: self-test %s: %s\n", c->name, why);
            ok = false;
        }
    }
    char why[1024] = "";
    if (ok && !wf_obj_same_text("data and symbols", (const char*)o[0].text.data + o[0].data_text_at,
                                (const char*)o[1].text.data + o[1].data_text_at, why, sizeof(why)))
    {
        fprintf(stderr, "wf_opt_corpus_test: self-test: %s\n", why);
        ok = false;
    }
    wf_obj_free(&o[0]);
    wf_obj_free(&o[1]);
    // The same code over other data, and objects that cannot be read.
    static const char head[] = ".text\n.globl f\n.type f, @function\nf: negl %eax\n1: negl %ecx\n2: retq\n.size f, .-f\n";
    for (uint32_t c = 0u; c < sizeof(wf_ct_data) / sizeof(wf_ct_data[0]) && ok; c += 1u)
    {
        for (uint32_t i = 0u; i < 2u && ok; i += 1u)
        {
            char text[256];
            snprintf(text, sizeof(text), "%s%s\n", head, wf_ct_data[c][1u + i]);
            ok = wf_ct_assemble(tools, text, temp) && wf_obj_load(&o[i], temp, tools->objdump, tools->readobj);
        }
        if (ok && (!wf_obj_same(&o[0], &o[0], why, sizeof(why)) || wf_obj_same(&o[0], &o[1], why, sizeof(why))))
        {
            fprintf(stderr, "wf_opt_corpus_test: self-test: %s compares equal\n", wf_ct_data[c][0]);
            ok = false;
        }
        wf_obj_free(&o[0]);
        wf_obj_free(&o[1]);
    }
    for (uint32_t i = 0u; i < sizeof(wf_ct_unreadable) / sizeof(wf_ct_unreadable[0]) && ok; i += 1u)
    {
        char text[256];
        snprintf(text, sizeof(text), ".text\n.globl f\n.type f, @function\nf:\n%s\n.size f, .-f\n", wf_ct_unreadable[i][1]);
        ok = wf_ct_assemble(tools, text, temp) && !wf_obj_load(&o[0], temp, tools->objdump, tools->readobj);
        if (!ok)
        {
            fprintf(stderr, "wf_opt_corpus_test: self-test: %s is accepted\n", wf_ct_unreadable[i][0]);
        }
        wf_obj_free(&o[0]);
    }
    if (fd >= 0)
    {
        (void)close(fd);
        (void)unlink(temp);
    }
    if (ok && !quiet)
    {
        printf("wf_opt_corpus_test: self-test PASS (%u pairs of bodies)\n", wf_ct_case_count);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

// NAME beside clang when it is there, else on the PATH.
static void wf_ct_tool(const char* clang, const char* name, char out[4096])
{
    const char* const slash = strrchr(clang, '/');
    snprintf(out, 4096u, "%.*s%s", slash != NULL ? (int)(slash + 1 - clang) : 0, clang, name);
    if (slash != NULL && access(out, X_OK) != 0)
    {
        snprintf(out, 4096u, "%s", name);
    }
}

int main(int argc, char** argv)
{
    const char* mode = NULL;
    const char* files[2] = { NULL, NULL };
    const char* object = NULL;
    uint32_t file_count = 0u;
    bool quiet = false;
    bool usage = false;
    WfCtTools tools = { .clang = "clang" };
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            i += 1;
            tools.clang = argv[i];
        }
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
        {
            i += 1;
            object = argv[i];
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            quiet = true;
        }
        else if (argv[i][0] == '-' && mode == NULL)
        {
            mode = argv[i];
        }
        else if (argv[i][0] != '-' && file_count < 2u)
        {
            files[file_count] = argv[i];
            file_count += 1u;
        }
        else
        {
            usage = true;
        }
    }
    wf_ct_tool(tools.clang, "llvm-objdump", tools.objdump);
    wf_ct_tool(tools.clang, "llvm-readobj", tools.readobj);
    bool ok = false;
    if (!usage && mode != NULL && strcmp(mode, "--self-test") == 0 && file_count == 0u)
    {
        ok = wf_ct_self_test(&tools, quiet);
    }
    else if (!usage && mode != NULL && strcmp(mode, "--verify-enc") == 0 && file_count == 1u)
    {
        ok = wf_ct_verify_enc(&tools, files[0], object, quiet);
    }
    else if (!usage && mode != NULL && strcmp(mode, "--decode") == 0 && file_count == 1u)
    {
        ok = wf_ct_decode(&tools, files[0], quiet);
    }
    else if (!usage && mode != NULL && strcmp(mode, "--compare") == 0 && file_count == 2u)
    {
        ok = wf_ct_compare(&tools, files[0], files[1], quiet);
    }
    else
    {
        fprintf(stderr, "usage: wf_opt_corpus_test --verify-enc FILE.wfenc [-o REF.o] | --compare REF.(o|s) CAND.o | --decode FILE.o | --self-test "
                        "[--clang PATH] [--quiet]\n");
    }
    return ok ? 0 : 1;
}
