// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// M1 DWARF 5 debug-information fixtures (#6604, part of #6180), included by tests/compiler/gates_fixtures.c:
//   wf_gates --fixture debug BUSTER_WF_CC CLANG [BUSTER_LD]
// Covers:
//   1. Planted-fault negative controls on DWARF verification, row checking and strip-debug identity.
//   2. --wf-dump-positions vs clang -Xclang -dump-tokens (prefixed/negative char constants, dense byte-list
//      initializers, floats, line-spliced names/keywords, macros, conditional #line in Order A and Order B).
//   3. Conditional #line double-included header in both Order A and Order B (distinct presumed locations in DWARF).
//   4. Two short deferred functions from different presumed files in one encoder flush (ordinary + packed unity,
//      across multiple --tile-target sizes).
//   5. always_inline and C17 inline-only calls (identical machine code, caller line only, no callee variables).
//   6. CLI options (-g/-g0/-g1/-g2/-g3/aliases, -gno-column-info/-gcolumn-info, refused -g*, two matching
//      -fdebug-prefix-map= last-wins, -g --wf-pipe, buster-opt -O0 vs -O1/-O2, non-dbg buster-wf refusal).
//   7. Edge units and I/O paths (data-only TU without .debug_aranges, > 2 MiB .text unit, MAP_SHARED existing-file
//      rewrite vs fresh writev, single-process @manifest batch).
//   8. Linking -g1 objects with GNU ld, lld and buster-ld (plain and --gc-sections), verifying and symbolizing.

#define BUSTER_WF_DG_MAX_TOKS 2048u

typedef struct WfDgTools WfDgTools;
struct WfDgTools
{
    char dwarfdump[PATH_MAX];
    char objcopy[PATH_MAX];
    char symbolizer[PATH_MAX];
    char lld[PATH_MAX];
    char opt_cc[PATH_MAX];
    char wf_bin[PATH_MAX];
    bool has_lld;
    bool has_opt_cc;
    bool has_wf_bin;
};

typedef struct WfDgLoc WfDgLoc;
struct WfDgLoc
{
    char file[128];
    uint32_t line;
    uint32_t col;
};

typedef struct WfDgClangTok WfDgClangTok;
struct WfDgClangTok
{
    WfDgLoc exp;
    WfDgLoc spell;
    bool is_ident;
    char text[64];
};

typedef struct WfDgBusterTok WfDgBusterTok;
struct WfDgBusterTok
{
    WfDgLoc loc;
    uint32_t kind;
};

// ---------------------------------------------------------------------------
// 1. Tool lookup, file helpers and DWARF checkers
// ---------------------------------------------------------------------------

static void wf_dg_sibling(const char* ref, const char* name, char out[PATH_MAX], bool* found)
{
    bool ok = false;
    const char* const slash = strrchr(ref, '/');
    if (slash != NULL)
    {
        const int n = snprintf(out, PATH_MAX, "%.*s/%s", (int)(slash - ref), ref, name);
        ok = n > 0 && (size_t)n < PATH_MAX && access(out, X_OK) == 0;
    }
    if (!ok)
    {
        snprintf(out, PATH_MAX, "%s", name);
    }
    if (found != NULL)
    {
        *found = ok;
    }
}

static void wf_dg_init_tools(const WfFx* fx, WfDgTools* tools)
{
    memset(tools, 0, sizeof(*tools));
    wf_dg_sibling(fx->clang, "llvm-dwarfdump", tools->dwarfdump, NULL);
    wf_dg_sibling(fx->clang, "llvm-objcopy", tools->objcopy, NULL);
    wf_dg_sibling(fx->clang, "llvm-symbolizer", tools->symbolizer, NULL);
    wf_dg_sibling(fx->clang, "ld.lld", tools->lld, &tools->has_lld);
    if (!tools->has_lld)
    {
        tools->has_lld = BUSTER_WF_FX_RUN(fx->out, fx->log, "sh", "-c", "command -v ld.lld >/dev/null 2>&1") == 0;
    }
    wf_dg_sibling(fx->cc, "buster-opt", tools->opt_cc, &tools->has_opt_cc);
    wf_dg_sibling(fx->cc, "buster-wf", tools->wf_bin, &tools->has_wf_bin);
}

static bool wf_dg_write_text(WfFx* fx, const char* rel, const char* text)
{
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "%s", rel);
    FILE* const fp = fopen(path, "wb");
    const size_t n = strlen(text);
    const bool wrote = fp != NULL && fwrite(text, 1u, n, fp) == n;
    const bool closed = fp != NULL && fclose(fp) == 0;
    if (!wrote || !closed)
    {
        wf_fx_fail(fx, "debug: could not write %s", rel);
    }
    return wrote && closed;
}

static char* wf_dg_read_all(const char* path, size_t* out_size)
{
    char* buf = NULL;
    size_t sz = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long len = ftell(fp);
            if (len >= 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                buf = (char*)malloc((size_t)len + 1u);
                if (buf != NULL)
                {
                    sz = fread(buf, 1u, (size_t)len, fp);
                    buf[sz] = '\0';
                }
            }
        }
        fclose(fp);
    }
    if (out_size != NULL)
    {
        *out_size = sz;
    }
    return buf;
}

static bool wf_dg_run_split(const char* cwd, const char* out_log, const char* err_log, char* const* argv)
{
    return wf_run_proc(argv, cwd, NULL, out_log, err_log, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0;
}

// Verifies an ELF object or executable with llvm-dwarfdump --verify (zero errors, zero warnings) and
// readelf --debug-dump=info,line,abbrev,ranges,aranges (exit 0, empty stderr).
static bool wf_dg_verify_dwarf(WfFx* fx, const WfDgTools* tools, const char* what, const char* path)
{
    char v_out[BUSTER_WF_FX_PATH];
    char r_out[BUSTER_WF_FX_PATH];
    char r_err[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, v_out, "dg_verify.log");
    wf_fx_out(fx, r_out, "dg_readelf.out");
    wf_fx_out(fx, r_err, "dg_readelf.err");
    bool ok = true;
    char* const av_v[] = { (char*)tools->dwarfdump, "--verify", (char*)path, NULL };
    if (wf_run_proc(av_v, fx->out, NULL, v_out, v_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT) != 0)
    {
        wf_fx_fail(fx, "%s: llvm-dwarfdump --verify failed:", what);
        if (!fx->quiet)
        {
            wf_fx_print_file(v_out);
        }
        ok = false;
    }
    else
    {
        size_t sz = 0u;
        char* const txt = wf_dg_read_all(v_out, &sz);
        const bool bad_msg = txt == NULL || strstr(txt, "No errors.") == NULL || strstr(txt, "warning:") != NULL ||
                             strstr(txt, "error:") != NULL || strstr(txt, "Error:") != NULL;
        if (bad_msg)
        {
            wf_fx_fail(fx, "%s: llvm-dwarfdump --verify reported warnings or errors:", what);
            if (!fx->quiet)
            {
                wf_fx_print_file(v_out);
            }
            ok = false;
        }
        free(txt);
    }
    if (ok)
    {
        char* const av_r[] = { "readelf", "--debug-dump=info,line,abbrev,ranges,aranges", (char*)path, NULL };
        struct stat st = { 0 };
        const bool re_ok = wf_dg_run_split(fx->out, r_out, r_err, av_r) && stat(r_err, &st) == 0 && st.st_size == 0;
        if (!re_ok)
        {
            wf_fx_fail(fx, "%s: readelf --debug-dump failed or warned:", what);
            if (!fx->quiet)
            {
                wf_fx_print_file(r_err);
            }
            ok = false;
        }
    }
    return ok;
}

// Strips debug sections from PLAIN_OBJ and DBG_OBJ via llvm-objcopy --strip-debug and requires byte identity.
static bool wf_dg_strip_same(WfFx* fx, const WfDgTools* tools, const char* what, const char* plain_obj, const char* dbg_obj)
{
    char sa[BUSTER_WF_FX_PATH];
    char sb[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, sa, "dg_strip_a.o");
    wf_fx_out(fx, sb, "dg_strip_b.o");
    bool ok = wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, tools->objcopy, "--strip-debug", plain_obj, sa), what) &&
              wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, tools->objcopy, "--strip-debug", dbg_obj, sb), what);
    if (ok && !wf_files_equal(sa, sb))
    {
        wf_fx_fail(fx, "%s: llvm-objcopy --strip-debug on -g object differs from plain object", what);
        ok = false;
    }
    return ok;
}

// Checks whether llvm-dwarfdump --debug-line output for OBJ contains a row matching LINE (and optional FILE_SUB).
static bool wf_dg_has_line_row(const WfFx* fx, const WfDgTools* tools, const char* obj, uint32_t want_line, const char* file_sub)
{
    char out[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, out, "dg_lines.txt");
    char* const av[] = { (char*)tools->dwarfdump, "--debug-line", (char*)obj, NULL };
    bool found = false;
    if (wf_run_proc(av, fx->out, NULL, out, out, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0)
    {
        FILE* const fp = fopen(out, "r");
        if (fp != NULL)
        {
            char file_names[64][256];
            uint32_t file_count = 0u;
            uint32_t cur_file = UINT32_MAX;
            char line[1024];
            while (fgets(line, sizeof(line), fp) != NULL)
            {
                unsigned idx = 0u;
                if (sscanf(line, "file_names[ %u]:", &idx) == 1 && idx < 64u)
                {
                    cur_file = idx;
                    file_names[idx][0] = '\0';
                    if (idx + 1u > file_count)
                    {
                        file_count = idx + 1u;
                    }
                }
                else if (cur_file < 64u && strstr(line, "name: \"") != NULL)
                {
                    const char* const q = strstr(line, "name: \"") + 7;
                    const char* const e = strchr(q, '"');
                    if (e != NULL)
                    {
                        const size_t n = (size_t)(e - q) < 255u ? (size_t)(e - q) : 255u;
                        memcpy(file_names[cur_file], q, n);
                        file_names[cur_file][n] = '\0';
                    }
                    cur_file = UINT32_MAX;
                }
                else if (strncmp(line, "0x", 2u) == 0 && strstr(line, "end_sequence") == NULL)
                {
                    unsigned long long addr = 0u;
                    unsigned ln = 0u;
                    unsigned col = 0u;
                    unsigned fid = 0u;
                    if (sscanf(line, "0x%llx %u %u %u", &addr, &ln, &col, &fid) == 4 && ln == want_line)
                    {
                        if (file_sub == NULL || (fid < file_count && strstr(file_names[fid], file_sub) != NULL))
                        {
                            found = true;
                        }
                    }
                }
            }
            fclose(fp);
        }
    }
    return found;
}

// Finds an ELF64 section's file offset and size inside raw image BYTES[0..SIZE).
static bool wf_dg_find_elf_section(const uint8_t* bytes, size_t size, const char* name, uint64_t* out_off, uint64_t* out_sz)
{
    bool found = false;
    if (size >= sizeof(Elf64_Ehdr))
    {
        Elf64_Ehdr eh;
        memcpy(&eh, bytes, sizeof(eh));
        if (eh.e_shoff != 0u && eh.e_shnum != 0u && eh.e_shstrndx < eh.e_shnum &&
            eh.e_shoff + (uint64_t)eh.e_shnum * sizeof(Elf64_Shdr) <= size)
        {
            Elf64_Shdr shstr;
            memcpy(&shstr, bytes + eh.e_shoff + (uint64_t)eh.e_shstrndx * sizeof(Elf64_Shdr), sizeof(shstr));
            if (shstr.sh_offset + shstr.sh_size <= size)
            {
                for (uint32_t i = 0u; i < eh.e_shnum && !found; i += 1u)
                {
                    Elf64_Shdr sh;
                    memcpy(&sh, bytes + eh.e_shoff + (uint64_t)i * sizeof(Elf64_Shdr), sizeof(sh));
                    if (sh.sh_name < shstr.sh_size && strcmp((const char*)(bytes + shstr.sh_offset + sh.sh_name), name) == 0 &&
                        sh.sh_offset + sh.sh_size <= size)
                    {
                        *out_off = sh.sh_offset;
                        *out_sz = sh.sh_size;
                        found = true;
                    }
                }
            }
        }
    }
    return found;
}

// Writes mutated buffer BYTES[0..SIZE) to PATH.
static bool wf_dg_write_bytes(const char* path, const uint8_t* bytes, size_t size)
{
    FILE* const fp = fopen(path, "wb");
    const bool ok = fp != NULL && fwrite(bytes, 1u, size, fp) == size;
    return fp != NULL && fclose(fp) == 0 && ok;
}

// Planted-fault negative tests: each seeded corruption in a valid -g1 object must be caught.
static void wf_dg_planted_faults(WfFx* fx, const WfDgTools* tools, const char* plain_obj, const char* valid_obj, uint32_t expected_line)
{
    size_t sz = 0u;
    uint8_t* const orig = (uint8_t*)wf_dg_read_all(valid_obj, &sz);
    uint8_t* const mut = orig != NULL ? (uint8_t*)malloc(sz) : NULL;
    char bad_obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, bad_obj, "dg_fault.o");
    if (orig == NULL || mut == NULL)
    {
        wf_fx_fail(fx, "planted faults: could not read %s", valid_obj);
    }
    else
    {
        uint64_t off = 0u;
        uint64_t sec_sz = 0u;
        // Fault 1: corrupted .debug_line unit_length.
        if (wf_dg_find_elf_section(orig, sz, ".debug_line", &off, &sec_sz) && sec_sz >= 16u)
        {
            memcpy(mut, orig, sz);
            mut[off + 0u] = 0xFFu;
            mut[off + 1u] = 0xFFu;
            mut[off + 2u] = 0xFFu;
            mut[off + 3u] = 0xFFu;
            WfFx ctrl = *fx;
            ctrl.bad = 0u;
            ctrl.quiet = true;
            if (!wf_dg_write_bytes(bad_obj, mut, sz) || wf_dg_verify_dwarf(&ctrl, tools, "fault1", bad_obj))
            {
                wf_fx_fail(fx, "planted fault 1 (corrupt .debug_line unit_length) was not rejected");
            }
        }
        else
        {
            wf_fx_fail(fx, "planted fault 1: missing .debug_line");
        }
        // Fault 2: undefined abbreviation code in .debug_info CU DIE.
        if (wf_dg_find_elf_section(orig, sz, ".debug_info", &off, &sec_sz) && sec_sz > 13u)
        {
            memcpy(mut, orig, sz);
            mut[off + 12u] = 0x7Fu;
            WfFx ctrl = *fx;
            ctrl.bad = 0u;
            ctrl.quiet = true;
            if (!wf_dg_write_bytes(bad_obj, mut, sz) || wf_dg_verify_dwarf(&ctrl, tools, "fault2", bad_obj))
            {
                wf_fx_fail(fx, "planted fault 2 (corrupt .debug_info abbrev code) was not rejected");
            }
        }
        else
        {
            wf_fx_fail(fx, "planted fault 2: missing .debug_info");
        }
        // Fault 3: dropped line row (replace .debug_line program bytes after set_address with DW_LNE_end_sequence).
        if (wf_dg_find_elf_section(orig, sz, ".debug_line", &off, &sec_sz) && sec_sz >= 20u)
        {
            uint32_t hdr_len = 0u;
            memcpy(&hdr_len, orig + off + 8u, 4u);
            const uint64_t prog_off = 12u + (uint64_t)hdr_len;
            if (prog_off + 16u < sec_sz)
            {
                memcpy(mut, orig, sz);
                // Keep 13-byte set_file + set_address prefix, then immediately emit end_sequence (0x00, 0x01, 0x01) + DW_LNS_advance_pc(0) padding.
                mut[off + prog_off + 13u] = 0x00u;
                mut[off + prog_off + 14u] = 0x01u;
                mut[off + prog_off + 15u] = 0x01u;
                for (uint64_t p = prog_off + 16u; p < sec_sz; p += 1u)
                {
                    mut[off + p] = 0x00u;
                }
                if (!wf_dg_write_bytes(bad_obj, mut, sz) || wf_dg_has_line_row(fx, tools, bad_obj, expected_line, NULL))
                {
                    wf_fx_fail(fx, "planted fault 3 (dropped line row) was not detected");
                }
            }
        }
        // Fault 4: 1-byte code mutation in .text must be caught by strip-debug identity check.
        if (wf_dg_find_elf_section(orig, sz, ".text", &off, &sec_sz) && sec_sz >= 1u)
        {
            memcpy(mut, orig, sz);
            mut[off] ^= 0xFFu;
            WfFx ctrl = *fx;
            ctrl.bad = 0u;
            ctrl.quiet = true;
            if (!wf_dg_write_bytes(bad_obj, mut, sz) || wf_dg_strip_same(&ctrl, tools, "fault4", plain_obj, bad_obj))
            {
                wf_fx_fail(fx, "planted fault 4 (.text 1-byte change) was not caught by strip-debug identity");
            }
        }
    }
    free(mut);
    free(orig);
}

// ---------------------------------------------------------------------------
// 2. Token position comparator vs clang -Xclang -dump-tokens
// ---------------------------------------------------------------------------

static const char* wf_dg_basename(const char* path)
{
    const char* const slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// Parses a "path:line:col" tuple inside [S, END) into LOC. Returns true if valid.
static bool wf_dg_parse_triple(const char* s, const char* end, WfDgLoc* loc)
{
    bool ok = false;
    const char* c2 = NULL;
    const char* c1 = NULL;
    for (const char* p = end; p > s; p -= 1)
    {
        if (p[-1] == ':')
        {
            if (c2 == NULL)
            {
                c2 = p - 1;
            }
            else if (c1 == NULL)
            {
                c1 = p - 1;
                break;
            }
        }
    }
    if (c1 != NULL && c2 != NULL && c1 > s && c2 > c1 + 1 && end > c2 + 1)
    {
        char* e1 = NULL;
        char* e2 = NULL;
        const unsigned long ln = strtoul(c1 + 1, &e1, 10);
        const unsigned long col = strtoul(c2 + 1, &e2, 10);
        if (e1 == c2 && e2 == end)
        {
            char raw[PATH_MAX];
            const size_t plen = (size_t)(c1 - s) < sizeof(raw) - 1u ? (size_t)(c1 - s) : sizeof(raw) - 1u;
            memcpy(raw, s, plen);
            raw[plen] = '\0';
            snprintf(loc->file, sizeof(loc->file), "%s", wf_dg_basename(raw));
            loc->line = (uint32_t)ln;
            loc->col = (uint32_t)col;
            ok = true;
        }
    }
    return ok;
}

// Parses clang -Xclang -dump-tokens stderr file into TOKS[0..MAX).
static uint32_t wf_dg_parse_clang_tokens(const char* path, WfDgClangTok* toks, uint32_t max_toks)
{
    uint32_t count = 0u;
    FILE* const fp = fopen(path, "r");
    if (fp != NULL)
    {
        char line[4096];
        while (fgets(line, sizeof(line), fp) != NULL && count < max_toks)
        {
            if (strncmp(line, "eof ", 4u) == 0)
            {
                continue;
            }
            const char* const loc_tag = strstr(line, "Loc=<");
            if (loc_tag == NULL)
            {
                continue;
            }
            const char* const loc_start = loc_tag + 5;
            const char* loc_end = strchr(loc_start, '>');
            if (loc_end == NULL)
            {
                continue;
            }
            // Primary expansion loc ends at first space or '<' or '>'.
            const char* exp_end = loc_start;
            while (exp_end < loc_end && *exp_end != ' ' && *exp_end != '<' && *exp_end != '>')
            {
                exp_end += 1;
            }
            WfDgClangTok t;
            memset(&t, 0, sizeof(t));
            if (wf_dg_parse_triple(loc_start, exp_end, &t.exp))
            {
                t.spell = t.exp;
                // Extract last <Spelling=path:line:col> if present.
                const char* sp = strstr(loc_start, "Spelling=");
                while (sp != NULL)
                {
                    const char* const sp_s = sp + 9;
                    const char* sp_e = sp_s;
                    while (*sp_e != '\0' && *sp_e != '>' && *sp_e != ' ' && *sp_e != '\n')
                    {
                        sp_e += 1;
                    }
                    (void)wf_dg_parse_triple(sp_s, sp_e, &t.spell);
                    sp = strstr(sp_e, "Spelling=");
                }
                const char* const sp0 = strchr(line, ' ');
                const char* const q1 = sp0 != NULL ? strchr(sp0, '\'') : NULL;
                const char* const q2 = q1 != NULL ? strchr(q1 + 1, '\'') : NULL;
                if (q1 != NULL && q2 != NULL && q2 > q1 + 1)
                {
                    const size_t n = (size_t)(q2 - (q1 + 1)) < sizeof(t.text) - 1u ? (size_t)(q2 - (q1 + 1)) : sizeof(t.text) - 1u;
                    memcpy(t.text, q1 + 1, n);
                    t.text[n] = '\0';
                }
                t.is_ident = strncmp(line, "identifier ", 11u) == 0;
                toks[count++] = t;
            }
        }
        fclose(fp);
    }
    return count;
}

// Parses buster-cc --wf-dump-positions stdout file into TOKS[0..MAX).
static uint32_t wf_dg_parse_buster_tokens(const char* path, WfDgBusterTok* toks, uint32_t max_toks)
{
    uint32_t count = 0u;
    FILE* const fp = fopen(path, "r");
    if (fp != NULL)
    {
        char line[4096];
        while (fgets(line, sizeof(line), fp) != NULL && count < max_toks)
        {
            const char* const tab = strchr(line, '\t');
            if (tab != NULL)
            {
                WfDgBusterTok t;
                memset(&t, 0, sizeof(t));
                if (wf_dg_parse_triple(line, tab, &t.loc))
                {
                    t.kind = (uint32_t)strtoul(tab + 1, NULL, 10);
                    toks[count++] = t;
                }
            }
        }
        fclose(fp);
    }
    return count;
}

static bool wf_dg_loc_eq(const WfDgLoc* a, const WfDgLoc* b)
{
    return a->line == b->line && a->col == b->col && strcmp(a->file, b->file) == 0;
}

// Compares buster-cc --wf-dump-positions against clang -Xclang -dump-tokens on SRC.
// If AFTER_LINE > 0, aligns both streams at the first token with line >= AFTER_LINE (used after WF_TOK_RAW_BYTES).
// If SHIFT_ONE is true, shifts token 0 by +1 line as a negative control.
static void wf_dg_check_positions(WfFx* fx, const char* name, const char* src_rel, const char* inc_rel, uint32_t after_line, bool shift_one)
{
    char src[BUSTER_WF_FX_PATH];
    char inc[BUSTER_WF_FX_PATH];
    char c_out[BUSTER_WF_FX_PATH];
    char c_err[BUSTER_WF_FX_PATH];
    char b_out[BUSTER_WF_FX_PATH];
    char b_err[BUSTER_WF_FX_PATH];
    char b_obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "%s", src_rel);
    wf_fx_out(fx, inc, "%s", inc_rel);
    wf_fx_out(fx, c_out, "dg_pos_c.out");
    wf_fx_out(fx, c_err, "dg_pos_c.err");
    wf_fx_out(fx, b_out, "dg_pos_b.out");
    wf_fx_out(fx, b_err, "dg_pos_b.err");
    wf_fx_out(fx, b_obj, "dg_pos_b.o");

    char* const av_c[] = { (char*)fx->clang, "-fsyntax-only", "-Xclang", "-dump-tokens", "-I", inc, src, NULL };
    char* const av_b[] = { (char*)fx->cc, "-w", "-c", "-g1", "--wf-dump-positions", "-I", inc, src, "-o", b_obj, NULL };
    const bool c_ok = wf_dg_run_split(fx->out, c_out, c_err, av_c);
    const bool b_ok = wf_dg_run_split(fx->out, b_out, b_err, av_b);
    if (!c_ok || !b_ok)
    {
        wf_fx_fail(fx, "positions %s: %s failed", name, !c_ok ? "clang -dump-tokens" : "buster-cc --wf-dump-positions");
    }
    else
    {
        WfDgClangTok* const ct = (WfDgClangTok*)calloc(BUSTER_WF_DG_MAX_TOKS, sizeof(*ct));
        WfDgBusterTok* const bt = (WfDgBusterTok*)calloc(BUSTER_WF_DG_MAX_TOKS, sizeof(*bt));
        if (ct == NULL || bt == NULL)
        {
            wf_fx_fail(fx, "positions %s: out of memory", name);
        }
        else
        {
            const uint32_t cn = wf_dg_parse_clang_tokens(c_err, ct, BUSTER_WF_DG_MAX_TOKS);
            const uint32_t bn = wf_dg_parse_buster_tokens(b_out, bt, BUSTER_WF_DG_MAX_TOKS);
            uint32_t ci = 0u;
            uint32_t bi = 0u;
            if (after_line != 0u)
            {
                while (ci < cn && ct[ci].exp.line < after_line)
                {
                    ci += 1u;
                }
                while (bi < bn && bt[bi].loc.line < after_line)
                {
                    bi += 1u;
                }
            }
            const uint32_t crem = cn - ci;
            const uint32_t brem = bn - bi;
            if (shift_one && brem > 0u)
            {
                bt[bi].loc.line += 1u;
            }
            if (crem == 0u || crem != brem)
            {
                wf_fx_fail(fx, "positions %s: token count mismatch (clang=%u, buster=%u)", name, crem, brem);
            }
            else
            {
                uint32_t mismatches = 0u;
                for (uint32_t k = 0u; k < crem; k += 1u)
                {
                    const WfDgClangTok* const c = &ct[ci + k];
                    const WfDgBusterTok* const b = &bt[bi + k];
                    if (!wf_dg_loc_eq(&b->loc, &c->exp) && !wf_dg_loc_eq(&b->loc, &c->spell))
                    {
                        if (mismatches < 5u)
                        {
                            wf_fx_fail(fx, "positions %s [%u]: clang exp=%s:%u:%u spell=%s:%u:%u vs buster=%s:%u:%u",
                                       name, k, c->exp.file, c->exp.line, c->exp.col,
                                       c->spell.file, c->spell.line, c->spell.col,
                                       b->loc.file, b->loc.line, b->loc.col);
                        }
                        mismatches += 1u;
                    }
                }
            }
        }
        free(ct);
        free(bt);
    }
}

static void wf_dg_test_positions(WfFx* fx)
{
    // 1. Prefixed & negative/escaped char constants, floats, line-spliced names and keywords.
    wf_dg_write_text(fx, "pos_lex_edge.c",
                     "int f(void)\n"
                     "{\n"
                     "    int a = L'a';\n"
                     "    int b = u'b';\n"
                     "    int c = U'c';\n"
                     "    int d = u8\"d\"[0];\n"
                     "    int e = '\\xff' + '\\n' + '\\x7f';\n"
                     "    double x = 3.14159f + 1e-5 + 0x1.fp+3;\n"
                     "    int fo\\\n"
                     "o = a + b + c + d + e;\n"
                     "    ret\\\n"
                     "urn foo + (int)x;\n"
                     "}\n");
    wf_dg_check_positions(fx, "lex_edge", "pos_lex_edge.c", ".", 0u, false);

    // Negative control: 1-line shift must fail.
    WfFx ctrl = *fx;
    ctrl.bad = 0u;
    ctrl.quiet = true;
    wf_dg_check_positions(&ctrl, "lex_edge_control", "pos_lex_edge.c", ".", 0u, true);
    if (ctrl.bad == 0u)
    {
        wf_fx_fail(fx, "positions negative control: a 1-line shift was not detected");
    }

    // 2. Dense hex + decimal byte-list initializers (hits wf_lex_try_raw_bytes_cold), checking tokens AFTER them.
    wf_dg_write_text(fx, "pos_raw_bytes.c",
                     "static const unsigned char hex_tbl[] = {\n"
                     "    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,\n"
                     "    0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,\n"
                     "    0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f\n"
                     "};\n"
                     "static const unsigned char dec_tbl[] = {\n"
                     "    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,\n"
                     "    17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,\n"
                     "    33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48\n"
                     "};\n"
                     "int after_raw(int i)\n"
                     "{\n"
                     "    return (int)hex_tbl[i & 31] + (int)dec_tbl[i & 31];\n"
                     "}\n");
    wf_dg_check_positions(fx, "raw_bytes_after", "pos_raw_bytes.c", ".", 11u, false);

    // 3. Macros: object-like, function-like across lines, paste, stringize.
    wf_dg_write_text(fx, "pos_macros.c",
                     "#define CONST 42\n"
                     "#define ADD(x, y) ((x) + (y))\n"
                     "#define CAT(a, b) a##b\n"
                     "#define STR(s) #s\n"
                     "int foo_bar(int z) { return z + CONST; }\n"
                     "int use_macros(void)\n"
                     "{\n"
                     "    const char* s = STR(hello);\n"
                     "    int v = ADD(\n"
                     "        10,\n"
                     "        20\n"
                     "    );\n"
                     "    return CAT(foo_, bar)(v) + (int)s[0];\n"
                     "}\n");
    wf_dg_check_positions(fx, "macros", "pos_macros.c", ".", 0u, false);
}

// ---------------------------------------------------------------------------
// 3. Conditional #line double-included header (Order A and Order B)
// ---------------------------------------------------------------------------

static void wf_dg_test_hashline_orders(WfFx* fx, const WfDgTools* tools)
{
    wf_dg_write_text(fx, "hl_hdr.h",
                     "#if USE_LINE\n"
                     "#line 500 \"virt_hdr.c\"\n"
                     "#endif\n"
                     "static __attribute__((noinline)) int FN_NAME(int x)\n"
                     "{\n"
                     "    return x + DELTA;\n"
                     "}\n");
    wf_dg_write_text(fx, "hl_order_a.c",
                     "#define USE_LINE 1\n"
                     "#define FN_NAME f_first\n"
                     "#define DELTA 1\n"
                     "#include \"hl_hdr.h\"\n"
                     "#undef USE_LINE\n"
                     "#undef FN_NAME\n"
                     "#undef DELTA\n"
                     "#define USE_LINE 0\n"
                     "#define FN_NAME f_second\n"
                     "#define DELTA 2\n"
                     "#include \"hl_hdr.h\"\n"
                     "int call_both(int x) { return f_first(x) + f_second(x); }\n");
    wf_dg_write_text(fx, "hl_order_b.c",
                     "#define USE_LINE 0\n"
                     "#define FN_NAME f_first\n"
                     "#define DELTA 1\n"
                     "#include \"hl_hdr.h\"\n"
                     "#undef USE_LINE\n"
                     "#undef FN_NAME\n"
                     "#undef DELTA\n"
                     "#define USE_LINE 1\n"
                     "#define FN_NAME f_second\n"
                     "#define DELTA 2\n"
                     "#include \"hl_hdr.h\"\n"
                     "int call_both(int x) { return f_first(x) + f_second(x); }\n");

    wf_dg_check_positions(fx, "hashline_order_a", "hl_order_a.c", ".", 0u, false);
    wf_dg_check_positions(fx, "hashline_order_b", "hl_order_b.c", ".", 0u, false);

    static const char* const units[2] = { "hl_order_a.c", "hl_order_b.c" };
    for (uint32_t u = 0u; u < 2u; u += 1u)
    {
        char src[BUSTER_WF_FX_PATH];
        char plain_o[BUSTER_WF_FX_PATH];
        char dbg_o[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, src, "%s", units[u]);
        wf_fx_out(fx, plain_o, "hl_%u_plain.o", u);
        wf_fx_out(fx, dbg_o, "hl_%u_dbg.o", u);
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-c", src, "-o", plain_o), units[u]) &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", dbg_o), units[u]))
        {
            (void)wf_dg_verify_dwarf(fx, tools, units[u], dbg_o);
            (void)wf_dg_strip_same(fx, tools, units[u], plain_o, dbg_o);
            // Both presumed locations for `return x + DELTA;` must appear: virt_hdr.c:502 AND hl_hdr.h:6.
            if (!wf_dg_has_line_row(fx, tools, dbg_o, 502u, "virt_hdr.c") ||
                !wf_dg_has_line_row(fx, tools, dbg_o, 6u, "hl_hdr.h"))
            {
                wf_fx_fail(fx, "%s: missing distinct presumed locations virt_hdr.c:502 and hl_hdr.h:6", units[u]);
            }
            if (u == 0u)
            {
                wf_dg_planted_faults(fx, tools, plain_o, dbg_o, 502u);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 4. Two short deferred functions from different presumed files in one flush
// ---------------------------------------------------------------------------

static void wf_dg_test_deferred_flush(WfFx* fx, const WfDgTools* tools)
{
    static const char body[] =
        "#line 101 \"def_alpha.c\"\n"
        "static inline int def_alpha(int x)\n"
        "{\n"
        "    return x + 11;\n"
        "}\n"
        "#line 201 \"def_beta.c\"\n"
        "static inline int def_beta(int x)\n"
        "{\n"
        "    return x * 3;\n"
        "}\n"
        "#line 1 \"def_main.c\"\n"
        "int (*get_a(void))(int) { return def_alpha; }\n"
        "int (*get_b(void))(int) { return def_beta; }\n"
        "int use_deferred(int x) { return def_alpha(x) + def_beta(x); }\n";
    wf_dg_write_text(fx, "def_ordinary.c", body);

    // Packed unity variant: large enough (> 512 KiB) to activate unity mode in buster-cc.
    char unity_path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, unity_path, "def_unity.c");
    FILE* const ufp = fopen(unity_path, "wb");
    if (ufp != NULL)
    {
        fprintf(ufp, "%s", body);
        for (uint32_t i = 0u; i < 6000u; i += 1u)
        {
            fprintf(ufp, "static inline int pad_u_%u(int x) { return x + %u; } /* unity padding comment %08u */\n", i, i, i);
        }
        fprintf(ufp, "int use_unity_pad(int x) { return pad_u_0(x) + pad_u_5999(x); }\n");
        fclose(ufp);
    }
    else
    {
        wf_fx_fail(fx, "deferred flush: could not write def_unity.c");
    }

    static const char* const srcs[2] = { "def_ordinary.c", "def_unity.c" };
    static const char* const tiles[5] = { NULL, "64", "128", "512", "4096" };
    for (uint32_t s = 0u; s < 2u; s += 1u)
    {
        char src[BUSTER_WF_FX_PATH];
        char plain_o[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, src, "%s", srcs[s]);
        wf_fx_out(fx, plain_o, "def_%u_plain.o", s);
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-c", src, "-o", plain_o), srcs[s]))
        {
            for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(tiles); t += 1u)
            {
                char dbg_o[BUSTER_WF_FX_PATH];
                char label[128];
                wf_fx_out(fx, dbg_o, "def_%u_t%u.o", s, t);
                snprintf(label, sizeof(label), "%s tile=%s", srcs[s], tiles[t] != NULL ? tiles[t] : "default");
                const int rc = tiles[t] != NULL
                                   ? BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "--tile-target", tiles[t], "-c", src, "-o", dbg_o)
                                   : BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", dbg_o);
                if (wf_fx_need(fx, rc, label))
                {
                    (void)wf_dg_verify_dwarf(fx, tools, label, dbg_o);
                    (void)wf_dg_strip_same(fx, tools, label, plain_o, dbg_o);
                    if (!wf_dg_has_line_row(fx, tools, dbg_o, 103u, "def_alpha.c") ||
                        !wf_dg_has_line_row(fx, tools, dbg_o, 203u, "def_beta.c"))
                    {
                        wf_fx_fail(fx, "%s: missing deferred rows def_alpha.c:103 or def_beta.c:203", label);
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 5. always_inline and C17 inline-only calls
// ---------------------------------------------------------------------------

static void wf_dg_test_inline_calls(WfFx* fx, const WfDgTools* tools)
{
    wf_dg_write_text(fx, "inline_calls.c",
                     "static __attribute__((always_inline)) inline int ai_add(int x)\n"
                     "{\n"
                     "    int tmp = x + 7;\n"
                     "    return tmp * 2;\n"
                     "}\n"
                     "inline int c17_only(int x)\n"
                     "{\n"
                     "    int y = x - 3;\n"
                     "    return y + 1;\n"
                     "}\n"
                     "extern inline int c17_only(int x);\n"
                     "int caller(int x)\n"
                     "{\n"
                     "    int a = ai_add(x);\n"
                     "    int b = c17_only(a);\n"
                     "    return a + b;\n"
                     "}\n");
    char src[BUSTER_WF_FX_PATH];
    char plain_o[BUSTER_WF_FX_PATH];
    char dbg_o[BUSTER_WF_FX_PATH];
    char info_out[BUSTER_WF_FX_PATH];
    char line_out[BUSTER_WF_FX_PATH];
    char nm_out[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "inline_calls.c");
    wf_fx_out(fx, plain_o, "inline_plain.o");
    wf_fx_out(fx, dbg_o, "inline_dbg.o");
    wf_fx_out(fx, info_out, "inline_info.txt");
    wf_fx_out(fx, line_out, "inline_line.txt");
    wf_fx_out(fx, nm_out, "inline_nm.txt");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-c", src, "-o", plain_o), "inline plain") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g", "-c", src, "-o", dbg_o), "inline -g"))
    {
        (void)wf_dg_verify_dwarf(fx, tools, "inline_calls", dbg_o);
        (void)wf_dg_strip_same(fx, tools, "inline_calls", plain_o, dbg_o);

        // No DW_TAG_inlined_subroutine, DW_TAG_formal_parameter or DW_TAG_variable in -g1.
        char* const av_i[] = { (char*)tools->dwarfdump, "--debug-info", dbg_o, NULL };
        if (wf_run_proc(av_i, fx->out, NULL, info_out, info_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0)
        {
            char* const txt = wf_dg_read_all(info_out, NULL);
            if (txt == NULL || strstr(txt, "DW_TAG_inlined_subroutine") != NULL ||
                strstr(txt, "DW_TAG_variable") != NULL || strstr(txt, "DW_TAG_formal_parameter") != NULL)
            {
                wf_fx_fail(fx, "inline_calls: unexpected inlined_subroutine or variable DIE in M1 -g");
            }
            free(txt);
        }

        // Find caller's start offset in .text via nm -S, then verify every line row in caller stays on lines 12..17 (never 1..5).
        char* const av_nm[] = { "nm", "-S", "--defined-only", dbg_o, NULL };
        uint64_t caller_lo = UINT64_MAX;
        uint64_t caller_hi = 0u;
        if (wf_run_proc(av_nm, fx->out, NULL, nm_out, nm_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0)
        {
            FILE* const fp = fopen(nm_out, "r");
            if (fp != NULL)
            {
                char lbuf[512];
                while (fgets(lbuf, sizeof(lbuf), fp) != NULL)
                {
                    unsigned long long v = 0u;
                    unsigned long long s = 0u;
                    char sym[128] = "";
                    char kind = '\0';
                    if (sscanf(lbuf, "%llx %llx %c %127s", &v, &s, &kind, sym) == 4 && strcmp(sym, "caller") == 0)
                    {
                        caller_lo = (uint64_t)v;
                        caller_hi = (uint64_t)(v + s);
                    }
                }
                fclose(fp);
            }
        }
        char* const av_l[] = { (char*)tools->dwarfdump, "--debug-line", dbg_o, NULL };
        if (caller_lo == UINT64_MAX || wf_run_proc(av_l, fx->out, NULL, line_out, line_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT) != 0)
        {
            wf_fx_fail(fx, "inline_calls: could not read caller range or debug_line");
        }
        else
        {
            FILE* const fp = fopen(line_out, "r");
            bool saw_call_line = false;
            bool bad_callee_line = false;
            if (fp != NULL)
            {
                char lbuf[1024];
                while (fgets(lbuf, sizeof(lbuf), fp) != NULL)
                {
                    if (strncmp(lbuf, "0x", 2u) == 0 && strstr(lbuf, "end_sequence") == NULL)
                    {
                        unsigned long long addr = 0u;
                        unsigned ln = 0u;
                        if (sscanf(lbuf, "0x%llx %u", &addr, &ln) == 2 && (uint64_t)addr >= caller_lo && (uint64_t)addr < caller_hi)
                        {
                            if (ln == 14u)
                            {
                                saw_call_line = true;
                            }
                            if (ln != 0u && (ln < 12u || ln > 17u))
                            {
                                bad_callee_line = true;
                            }
                        }
                    }
                }
                fclose(fp);
            }
            if (!saw_call_line || bad_callee_line)
            {
                wf_fx_fail(fx, "inline_calls: caller rows wrong (saw_call_line=%d bad_callee_line=%d)", saw_call_line ? 1 : 0, bad_callee_line ? 1 : 0);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 6. CLI options, prefix maps, --wf-pipe, buster-opt and buster-wf
// ---------------------------------------------------------------------------

static void wf_dg_test_options(WfFx* fx, const WfDgTools* tools)
{
    wf_dg_write_text(fx, "opt_unit.c",
                     "#line 40 \"/fake/src/sub/mapped.h\"\n"
                     "int helper_mapped(int x)\n"
                     "{\n"
                     "    return x + 10;\n"
                     "}\n"
                     "#line 10 \"opt_unit.c\"\n"
                     "int opt_fn(int x)\n"
                     "{\n"
                     "    int y = helper_mapped(x);\n"
                     "    return y + 1;\n"
                     "}\n");
    char src[BUSTER_WF_FX_PATH];
    char plain_o[BUSTER_WF_FX_PATH];
    char g_o[BUSTER_WF_FX_PATH];
    char tmp_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "opt_unit.c");
    wf_fx_out(fx, plain_o, "opt_plain.o");
    wf_fx_out(fx, g_o, "opt_g.o");
    wf_fx_out(fx, tmp_o, "opt_tmp.o");

    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-c", src, "-o", plain_o), "opt plain") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g", "-c", src, "-o", g_o), "opt -g"))
    {
        // -g -g0 == plain; -g0 -g == -g; -g1 -g == -g; -g --wf-pipe == -g.
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g", "-g0", "-c", src, "-o", tmp_o), "-g -g0") &&
            !wf_files_equal(plain_o, tmp_o))
        {
            wf_fx_fail(fx, "options: -g -g0 differs from plain");
        }
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g0", "-g", "-c", src, "-o", tmp_o), "-g0 -g") &&
            !wf_files_equal(g_o, tmp_o))
        {
            wf_fx_fail(fx, "options: -g0 -g differs from -g");
        }
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-g", "-c", src, "-o", tmp_o), "-g1 -g"))
        {
            (void)wf_dg_verify_dwarf(fx, tools, "-g1 -g", tmp_o);
        }
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g", "--wf-pipe", "-c", src, "-o", tmp_o), "-g --wf-pipe") &&
            !wf_files_equal(g_o, tmp_o))
        {
            wf_fx_fail(fx, "options: -g --wf-pipe differs from -g");
        }

        // Accepted debug level aliases.
        static const char* const aliases[] = {
            "-g1", "-ggdb1", "-gline-tables-only", "-gmlt", "-g2", "-gdwarf", "-gdwarf-5", "-ggdb", "-ggdb2", "-glldb", "-g3", "-ggdb3",
        };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(aliases); i += 1u)
        {
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", aliases[i], "-c", src, "-o", tmp_o), aliases[i]))
            {
                (void)wf_dg_verify_dwarf(fx, tools, aliases[i], tmp_o);
                (void)wf_dg_strip_same(fx, tools, aliases[i], plain_o, tmp_o);
            }
        }

        // -gno-column-info zeroes all columns; -gno-column-info -gcolumn-info restores exact -g output.
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g", "-gno-column-info", "-c", src, "-o", tmp_o), "-gno-column-info"))
        {
            (void)wf_dg_verify_dwarf(fx, tools, "-gno-column-info", tmp_o);
            char lout[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, lout, "opt_nocol.txt");
            char* const av_l[] = { (char*)tools->dwarfdump, "--debug-line", tmp_o, NULL };
            if (wf_run_proc(av_l, fx->out, NULL, lout, lout, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0)
            {
                FILE* const fp = fopen(lout, "r");
                bool nonzero_col = false;
                if (fp != NULL)
                {
                    char lbuf[1024];
                    while (fgets(lbuf, sizeof(lbuf), fp) != NULL)
                    {
                        unsigned long long addr = 0u;
                        unsigned ln = 0u;
                        unsigned col = 0u;
                        if (strncmp(lbuf, "0x", 2u) == 0 && strstr(lbuf, "end_sequence") == NULL &&
                            sscanf(lbuf, "0x%llx %u %u", &addr, &ln, &col) == 3 && col != 0u)
                        {
                            nonzero_col = true;
                        }
                    }
                    fclose(fp);
                }
                if (nonzero_col)
                {
                    wf_fx_fail(fx, "options: -gno-column-info emitted a non-zero column");
                }
            }
        }
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g", "-gno-column-info", "-gcolumn-info", "-c", src, "-o", tmp_o), "-gcolumn-info") &&
            !wf_files_equal(g_o, tmp_o))
        {
            wf_fx_fail(fx, "options: -gno-column-info -gcolumn-info differs from -g");
        }

        // Two matching -fdebug-prefix-map= rules: last matching rule wins (for comp_dir, cu_name, dirs and #line).
        char map1[BUSTER_WF_FX_PATH + 32];
        char map2[BUSTER_WF_FX_PATH + 32];
        snprintf(map1, sizeof(map1), "-fdebug-prefix-map=%s=/pm_first", fx->out);
        snprintf(map2, sizeof(map2), "-fdebug-prefix-map=%s=/pm_second", fx->out);
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", map1, map2,
                                            "-fdebug-prefix-map=/fake/src=/hl_first",
                                            "-fdebug-prefix-map=/fake/src=/hl_second",
                                            "-c", src, "-o", tmp_o), "-fdebug-prefix-map="))
        {
            (void)wf_dg_verify_dwarf(fx, tools, "prefix-map", tmp_o);
            char dump_out[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, dump_out, "opt_pmap.txt");
            char* const av_d[] = { (char*)tools->dwarfdump, "--debug-info", "--debug-line", "opt_tmp.o", NULL };
            if (wf_run_proc(av_d, fx->out, NULL, dump_out, dump_out, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0)
            {
                char* const txt = wf_dg_read_all(dump_out, NULL);
                if (txt == NULL || strstr(txt, "/pm_second") == NULL || strstr(txt, "/hl_second") == NULL ||
                    strstr(txt, "/pm_first") != NULL || strstr(txt, "/hl_first") != NULL || strstr(txt, fx->out) != NULL)
                {
                    wf_fx_fail(fx, "options: -fdebug-prefix-map= did not apply last-wins rewriting cleanly");
                }
                free(txt);
            }
        }

        // Refused debug options must exit non-zero, name the option, and leave no output file.
        static const char* const refused[] = {
            "-gdwarf-2", "-gdwarf-3", "-gdwarf-4", "-gdwarf64", "-gsplit-dwarf", "-gz", "-gfoo",
            "-fdebug-prefix-map=noequals", "-fdebug-prefix-map==emptyold",
        };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(refused); i += 1u)
        {
            (void)unlink(tmp_o);
            const int rc = BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", refused[i], "-c", src, "-o", tmp_o);
            if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, refused[i]) || wf_path_exists(tmp_o))
            {
                wf_fx_fail(fx, "options: buster-cc %s was not refused cleanly (rc=%d)", refused[i], rc);
            }
            if (tools->has_opt_cc)
            {
                (void)unlink(tmp_o);
                const int orc = BUSTER_WF_FX_RUN(fx->out, fx->log, tools->opt_cc, "-w", "-O2", refused[i], "-c", src, "-o", tmp_o);
                if (!wf_fx_exited_refusing(orc) || !wf_file_has(fx->log, refused[i]) || wf_path_exists(tmp_o))
                {
                    wf_fx_fail(fx, "options: buster-opt -O2 %s was not refused cleanly (rc=%d)", refused[i], orc);
                }
            }
        }

        // buster-opt: -O1/-O2 refuses -g/-g1/-gline-tables-only; -O0 ignores -g (byte-identical to -O0 plain).
        if (tools->has_opt_cc)
        {
            static const char* const opt_refuse[] = { "-g", "-g1", "-gline-tables-only" };
            for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(opt_refuse); i += 1u)
            {
                (void)unlink(tmp_o);
                const int rc1 = BUSTER_WF_FX_RUN(fx->out, fx->log, tools->opt_cc, "-w", "-O1", opt_refuse[i], "-c", src, "-o", tmp_o);
                const int rc2 = BUSTER_WF_FX_RUN(fx->out, fx->log, tools->opt_cc, "-w", "-O2", opt_refuse[i], "-c", src, "-o", tmp_o);
                if (!wf_fx_exited_refusing(rc1) || !wf_fx_exited_refusing(rc2) || wf_path_exists(tmp_o))
                {
                    wf_fx_fail(fx, "options: buster-opt -O1/-O2 did not refuse %s (rc1=%d rc2=%d)", opt_refuse[i], rc1, rc2);
                }
            }
            char opt_o0_plain[BUSTER_WF_FX_PATH];
            char opt_o0_g[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, opt_o0_plain, "opt_o0_plain.o");
            wf_fx_out(fx, opt_o0_g, "opt_o0_g.o");
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, tools->opt_cc, "-w", "-O0", "-c", src, "-o", opt_o0_plain), "buster-opt -O0") &&
                wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, tools->opt_cc, "-w", "-O0", "-g", "-c", src, "-o", opt_o0_g), "buster-opt -O0 -g") &&
                !wf_files_equal(opt_o0_plain, opt_o0_g))
            {
                wf_fx_fail(fx, "options: buster-opt -O0 -g differs from buster-opt -O0");
            }
        }

        // Non-debug buster-wf build must refuse -g cleanly instead of silently omitting debug info.
        if (tools->has_wf_bin)
        {
            (void)unlink(tmp_o);
            const int wrc = BUSTER_WF_FX_RUN(fx->out, fx->log, tools->wf_bin, "-w", "-g", "-c", src, "-o", tmp_o);
            if (!wf_fx_exited_refusing(wrc) || wf_path_exists(tmp_o))
            {
                wf_fx_fail(fx, "options: non-debug buster-wf did not refuse -g (rc=%d)", wrc);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 7. Edge units and I/O paths (data-only, > 2 MiB .text, MAP_SHARED, @manifest)
// ---------------------------------------------------------------------------

static void wf_dg_test_edges_and_io(WfFx* fx, const WfDgTools* tools)
{
    // 7a. Data-only TU (no functions, no .debug_aranges).
    wf_dg_write_text(fx, "data_only.c", "int only_global = 123;\nstatic const char msg[] = \"hello\";\n");
    char src[BUSTER_WF_FX_PATH];
    char plain_o[BUSTER_WF_FX_PATH];
    char dbg_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "data_only.c");
    wf_fx_out(fx, plain_o, "data_only_plain.o");
    wf_fx_out(fx, dbg_o, "data_only_dbg.o");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-c", src, "-o", plain_o), "data_only plain") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", dbg_o), "data_only -g1"))
    {
        (void)wf_dg_verify_dwarf(fx, tools, "data_only", dbg_o);
        (void)wf_dg_strip_same(fx, tools, "data_only", plain_o, dbg_o);
        size_t sz = 0u;
        uint8_t* const bytes = (uint8_t*)wf_dg_read_all(dbg_o, &sz);
        uint64_t off = 0u;
        uint64_t ssz = 0u;
        if (bytes == NULL || wf_dg_find_elf_section(bytes, sz, ".debug_aranges", &off, &ssz))
        {
            wf_fx_fail(fx, "data_only: .debug_aranges must be omitted for code-less units");
        }
        free(bytes);
    }

    // 7b. > 2 MiB .text unit (exercises 4-byte LEB offsets in .debug_line and .debug_rnglists).
    wf_fx_out(fx, src, "big_text.c");
    wf_fx_out(fx, plain_o, "big_text_plain.o");
    wf_fx_out(fx, dbg_o, "big_text_dbg.o");
    FILE* const bfp = fopen(src, "wb");
    if (bfp != NULL)
    {
        for (uint32_t i = 0u; i < 24000u; i += 1u)
        {
            fprintf(bfp, "int big_fn_%u(int a, int b) { int c = a + %u; int d = b ^ c; int e = (c * 3) + (d * 5); return e + a + b; }\n", i, i);
        }
        fclose(bfp);
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-c", src, "-o", plain_o), "big_text plain") &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", dbg_o), "big_text -g1"))
        {
            size_t sz = 0u;
            uint8_t* const bytes = (uint8_t*)wf_dg_read_all(dbg_o, &sz);
            uint64_t toff = 0u;
            uint64_t tsz = 0u;
            if (bytes == NULL || !wf_dg_find_elf_section(bytes, sz, ".text", &toff, &tsz) || tsz <= (2u << 20))
            {
                wf_fx_fail(fx, "big_text: expected > 2 MiB .text, got %llu", (unsigned long long)tsz);
            }
            free(bytes);
            (void)wf_dg_verify_dwarf(fx, tools, "big_text", dbg_o);
            (void)wf_dg_strip_same(fx, tools, "big_text", plain_o, dbg_o);
        }
    }
    else
    {
        wf_fx_fail(fx, "big_text: could not generate source");
    }

    // 7c. Existing-file MAP_SHARED rewrite (on disk and /dev/shm tmpfs) byte-identical to fresh writev.
    char exist_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "hl_order_a.c");
    wf_fx_out(fx, dbg_o, "io_fresh.o");
    wf_fx_out(fx, exist_o, "io_exist.o");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", dbg_o), "io fresh"))
    {
        wf_dg_write_text(fx, "io_exist.o", "stale object placeholder bytes for existing rewrite test");
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", exist_o), "io exist") &&
            !wf_files_equal(dbg_o, exist_o))
        {
            wf_fx_fail(fx, "io: existing-file -g1 rewrite differs from fresh writev");
        }
        struct statfs sfs = { 0 };
        if (statfs("/dev/shm", &sfs) == 0 && sfs.f_type == TMPFS_MAGIC)
        {
            char shm_o[PATH_MAX];
            snprintf(shm_o, sizeof(shm_o), "/dev/shm/wf_dg_exist_%d.o", (int)getpid());
            FILE* const sfp = fopen(shm_o, "wb");
            if (sfp != NULL)
            {
                fprintf(sfp, "stale tmpfs placeholder");
                fclose(sfp);
                if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", src, "-o", shm_o), "io tmpfs exist") &&
                    !wf_files_equal(dbg_o, shm_o))
                {
                    wf_fx_fail(fx, "io: /dev/shm tmpfs MAP_SHARED -g1 rewrite differs from fresh writev");
                }
                (void)unlink(shm_o);
            }
        }
    }

    // 7d. Multi-unit text @manifest batch produces byte-identical -g1 objects to individual compiles.
    char mf_text[2048];
    uint32_t mlen = (uint32_t)snprintf(mf_text, sizeof(mf_text), "#buster-wf-manifest-v1\n");
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        char rel[32];
        char code[256];
        snprintf(rel, sizeof(rel), "mf_%u.c", i);
        snprintf(code, sizeof(code), "int mf_fn_%u(int x)\n{\n    int y = x + %u;\n    return y * 2;\n}\n", i, i + 1u);
        wf_dg_write_text(fx, rel, code);
        mlen += (uint32_t)snprintf(mf_text + mlen, sizeof(mf_text) - mlen, "job j%u\nsrc mf_%u.c\nobj mf_batch_%u.o\ndep \ntarget \n\n", i, i, i);
    }
    wf_dg_write_text(fx, "dg.manifest", mf_text);
    char mf_arg[BUSTER_WF_FX_PATH + 4];
    snprintf(mf_arg, sizeof(mf_arg), "@%s/dg.manifest", fx->out);
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", mf_arg), "@manifest -g1"))
    {
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            char one_rel[32];
            char one_o[BUSTER_WF_FX_PATH];
            char bat_o[BUSTER_WF_FX_PATH];
            snprintf(one_rel, sizeof(one_rel), "mf_%u.c", i);
            wf_fx_out(fx, one_o, "mf_one_%u.o", i);
            wf_fx_out(fx, bat_o, "mf_batch_%u.o", i);
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", one_rel, "-o", one_o), "manifest single") &&
                !wf_files_equal(one_o, bat_o))
            {
                wf_fx_fail(fx, "manifest: batch -g1 object mf_batch_%u.o differs from single compile", i);
            }
            (void)wf_dg_verify_dwarf(fx, tools, "manifest unit", bat_o);
        }
    }
}

// ---------------------------------------------------------------------------
// 8. Linking with GNU ld, lld and buster-ld (plain and --gc-sections)
// ---------------------------------------------------------------------------

static void wf_dg_test_linkers(WfFx* fx, const WfDgTools* tools)
{
    wf_dg_write_text(fx, "link_a.c",
                     "int dead_helper(int x)\n"
                     "{\n"
                     "    return x * 99;\n"
                     "}\n"
                     "int used_helper(int x)\n"
                     "{\n"
                     "    int y = x + 21;\n"
                     "    return y * 2;\n"
                     "}\n");
    wf_dg_write_text(fx, "link_main.c",
                     "#include <stdio.h>\n"
                     "int used_helper(int x);\n"
                     "int main(void)\n"
                     "{\n"
                     "    printf(\"%d\\n\", used_helper(0));\n"
                     "    return 0;\n"
                     "}\n");
    char sa[BUSTER_WF_FX_PATH];
    char sm[BUSTER_WF_FX_PATH];
    char oa[BUSTER_WF_FX_PATH];
    char om[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, sa, "link_a.c");
    wf_fx_out(fx, sm, "link_main.c");
    wf_fx_out(fx, oa, "link_a.o");
    wf_fx_out(fx, om, "link_main.o");

    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", sa, "-o", oa), "link_a -g1") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-w", "-g1", "-c", sm, "-o", om), "link_main -g1"))
    {
        struct
        {
            const char* name;
            char flag[BUSTER_WF_FX_PATH];
            bool enabled;
        } linkers[3];
        memset(linkers, 0, sizeof(linkers));
        linkers[0].name = "GNU ld";
        snprintf(linkers[0].flag, sizeof(linkers[0].flag), "-fuse-ld=bfd");
        linkers[0].enabled = true;
        linkers[1].name = "lld";
        snprintf(linkers[1].flag, sizeof(linkers[1].flag), "--ld-path=%s", tools->lld);
        linkers[1].enabled = tools->has_lld;
        linkers[2].name = "buster-ld";
        snprintf(linkers[2].flag, sizeof(linkers[2].flag), "--ld-path=%s", fx->extra);
        linkers[2].enabled = fx->extra[0] != '\0';

        for (uint32_t l = 0u; l < 3u; l += 1u)
        {
            if (!linkers[l].enabled)
            {
                continue;
            }
            for (uint32_t gc = 0u; gc < 2u; gc += 1u)
            {
                char exe[BUSTER_WF_FX_PATH];
                char out_txt[BUSTER_WF_FX_PATH];
                char nm_txt[BUSTER_WF_FX_PATH];
                char sym_txt[BUSTER_WF_FX_PATH];
                char label[128];
                wf_fx_out(fx, exe, "link_%u_%u", l, gc);
                wf_fx_out(fx, out_txt, "link_%u_%u.out", l, gc);
                wf_fx_out(fx, nm_txt, "link_%u_%u.nm", l, gc);
                wf_fx_out(fx, sym_txt, "link_%u_%u.sym", l, gc);
                snprintf(label, sizeof(label), "%s%s", linkers[l].name, gc != 0u ? " --gc-sections" : "");

                const int lrc = gc != 0u
                                    ? BUSTER_WF_FX_RUN(fx->out, fx->log, fx->clang, linkers[l].flag, "-no-pie", "-Wl,--gc-sections", om, oa, "-o", exe)
                                    : BUSTER_WF_FX_RUN(fx->out, fx->log, fx->clang, linkers[l].flag, "-no-pie", om, oa, "-o", exe);
                if (wf_fx_need(fx, lrc, label))
                {
                    // Run linked binary and verify output == "42\n".
                    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, out_txt, exe), label))
                    {
                        char* const out = wf_dg_read_all(out_txt, NULL);
                        if (out == NULL || strcmp(out, "42\n") != 0)
                        {
                            wf_fx_fail(fx, "link %s: wrong program output '%s'", label, out != NULL ? out : "");
                        }
                        free(out);
                    }
                    // Verify DWARF on linked executable.
                    (void)wf_dg_verify_dwarf(fx, tools, label, exe);
                    // Resolve used_helper address via nm + llvm-symbolizer and verify link_a.c:6..8.
                    char* const av_nm[] = { "nm", "--defined-only", exe, NULL };
                    char addr_hex[32] = "";
                    if (wf_run_proc(av_nm, fx->out, NULL, nm_txt, nm_txt, NULL, 0u, BUSTER_WF_FX_TIMEOUT) == 0)
                    {
                        FILE* const fp = fopen(nm_txt, "r");
                        if (fp != NULL)
                        {
                            char lbuf[512];
                            while (fgets(lbuf, sizeof(lbuf), fp) != NULL)
                            {
                                unsigned long long v = 0u;
                                char kind = '\0';
                                char sym[128] = "";
                                if (sscanf(lbuf, "%llx %c %127s", &v, &kind, sym) == 3 && strcmp(sym, "used_helper") == 0)
                                {
                                    snprintf(addr_hex, sizeof(addr_hex), "0x%llx", v);
                                    break;
                                }
                            }
                            fclose(fp);
                        }
                    }
                    if (addr_hex[0] == '\0')
                    {
                        wf_fx_fail(fx, "link %s: could not find used_helper symbol", label);
                    }
                    else
                    {
                        char* const av_sym[] = { (char*)tools->symbolizer, "-e", exe, addr_hex, NULL };
                        if (wf_run_proc(av_sym, fx->out, NULL, sym_txt, sym_txt, NULL, 0u, BUSTER_WF_FX_TIMEOUT) != 0)
                        {
                            wf_fx_fail(fx, "link %s: llvm-symbolizer failed", label);
                        }
                        else
                        {
                            char* const stxt = wf_dg_read_all(sym_txt, NULL);
                            if (stxt == NULL || strstr(stxt, "used_helper") == NULL || strstr(stxt, "link_a.c:") == NULL)
                            {
                                wf_fx_fail(fx, "link %s: llvm-symbolizer did not resolve used_helper to link_a.c (%s)", label, stxt != NULL ? stxt : "");
                            }
                            free(stxt);
                        }
                    }
                }
            }
        }
    }
}

static void wf_dg_debug(WfFx* fx)
{
    WfDgTools tools;
    wf_dg_init_tools(fx, &tools);
    wf_dg_test_positions(fx);
    wf_dg_test_hashline_orders(fx, &tools);
    wf_dg_test_deferred_flush(fx, &tools);
    wf_dg_test_inline_calls(fx, &tools);
    wf_dg_test_options(fx, &tools);
    wf_dg_test_edges_and_io(fx, &tools);
    wf_dg_test_linkers(fx, &tools);
    printf("debug fixtures: %u failures (positions, #line A/B, deferred flushes, inline, options, edges/IO, linkers%s)\n",
           fx->bad, fx->extra[0] != '\0' ? " + buster-ld" : "");
}
