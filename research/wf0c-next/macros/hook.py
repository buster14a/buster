# hook.py TREE: makes TREE's buster-cc print every token behind macro expansion, and compile nothing. For scratch copies only.
# In a tree from before the new planner, as main's, it also corrects faults that are known, and says so: that build isn't main. NOFIX=1 leaves them, for a
# comparison that shall say what main does.
import sys
t=sys.argv[1]
p=t+'/src/buster/compiler/unit.c'; s=open(p).read()
a='''        // A unit without a token of its own can have declarations of its headers that wait (demand.c), definitions among them.
        const bool only_headers ='''
assert s.count(a)==1
s=s.replace(a,'''        {
            WfTile* const dt = eng->tile;
            const bool dd = eng->pp_deferred_macro && eng->pp_deferred_pos < fill;
            const uint32_t de = dd ? eng->pp_deferred_pos : fill;
            wf_ppdump(eng, dt, de);
            if (dd && de != 0u)
            {
                memmove(dt->kind, dt->kind + de, fill - de);
                memmove(dt->data, dt->data + de, (size_t)(fill - de) * 4u);
                for (uint32_t dk = 0u; dk < dt->dyn_line_count; dk += 1u) dt->dyn_line_idx[dk] -= de;
                eng->pp_deferred_pos = 0u;
                pending_exp = 0u;
                fill -= de;
                dt->count = fill;
                continue;
            }
            if (!dd) { fill = 0u; pending_exp = 0u; dt->count = 0u; }
        }
'''+a)
open(p,'w').write(s)
p=t+'/src/buster/compiler/pp.c'; s=open(p).read()
s=s.rstrip('\n')+'''
#include <stdio.h>
static void wf_ppdump(WfEngine* eng, const WfTile* t, uint32_t n)
{
    static uint8_t b[1u << 20];
    // What is left of a unit that has failed says nothing.
    for (uint32_t i = 0u; i < n && !eng->failed; i += 1u)
    {
        const uint8_t k = t->kind[i];
        const uint32_t d = t->data[i];
        WfPpTok tok;
        memset(&tok, 0, sizeof(tok));
        tok.kind = k;
        tok.data = d;
        const uint32_t w = wf_pp_spell_tok_cold(eng, &tok, b, sizeof(b) - 1u);
        b[w] = 0u;
        // A bracket by its kind, not as a digraph: what is left of an invalid paste has no place to look that up. And a comma of a variadic
        // macro's plan has no place either.
        if (k >= WF_TOK_LBRACE && k <= WF_TOK_RBRACKET) { b[0] = (uint8_t)"{}[]"[k - WF_TOK_LBRACE]; b[1] = 0u; }
        // Its place, if it is spelled there: what `##` made of two tokens that make none has the call's place, or none in a plan.
        const uint8_t at = d < eng->src_arena_cap ? eng->src[d] : 0u;
        const bool punct = k >= WF_TOK_LPAREN && k <= WF_TOK_INC && k != WF_TOK_COMMA && (at == b[0] || at == '<' || at == ':' || at == '%');
        if (punct && d >= eng->cur_src_start && d < eng->cur_src_end) printf("%s@%u ", b, d - eng->cur_src_start);
        else if (k >= WF_TOK_LPAREN && k <= WF_TOK_INC) printf("%s ", b);
        else printf("%u:%s ", k, b);
        if (k == WF_TOK_SEMI) printf("\\n");
    }
    fflush(stdout);
}
'''
open(p,'w').write(s)
# A tree with the byte-by-byte reader of macro texts looks a number's spelling up at its offset in the copy without splices, and leaves
# `#` and `##` there: spells the wrong text. Both are put right here, so that a comparison doesn't find them again and again.
old = '        const uint32_t base_off = (uint32_t)(after_name + body_p);'
s=open(p).read()
import os
if old in s and not os.environ.get("NOFIX"):
    print("hook.py: known faults of this tree are corrected, so what it prints is not what it compiles; NOFIX=1 leaves them")
    s=s.replace('wf_pp_parse_num_tok_cold(eng, bp + s, p - s, cur_off, fl)','wf_pp_parse_num_tok_cold(eng, bp + s, p - s, work != src + after_name ? UINT32_MAX - 4096u : cur_off, fl)')
    s=s.replace('&ck, bp + p, clen, cur_off)','&ck, bp + p, clen, work != src + after_name ? UINT32_MAX - 4096u : cur_off)')
    s=s.replace('uint64_t punct = (uint64_t)_mm512_mask_cmple_epu8_mask(lanes, _mm512_sub_epi8(kinds, vfirst), vspan);','uint64_t punct = (uint64_t)_mm512_mask_cmple_epu8_mask(lanes, _mm512_sub_epi8(kinds, vfirst), vspan) | (uint64_t)_mm512_mask_cmpeq_epi8_mask(lanes, kinds, _mm512_set1_epi8((char)WF_TOK_PP_STR)) | (uint64_t)_mm512_mask_cmpeq_epi8_mask(lanes, kinds, _mm512_set1_epi8((char)WF_TOK_PP_PASTE));')
    # and a `\\` that a splice leaves at the end of a line is no other splice.
    s=s.replace("c == '\\\\' && (q >= body_bytes || bp[q] == '\\n' || bp[q] == '\\r')","c == '\\\\' && q >= body_bytes")
    # Its plans give each __LINE__ in the arguments of a call the call's line, take a string for a name in `#x ## y`, and are given up for a
    # function-like macro's name at the end of an argument unless the file ends in this tile.
    def rep(a, b):
        global s
        assert s.count(a) == 1, a
        s = s.replace(a, b)
    if "the general expander does (#6213)" not in s:
        rep("""#if BUSTER_WF_CXX
                // `#x ## _suffix` and `L ## #x` make one string: the general expander does.
""", "#if 1\n")
    rep("""    ctx->need_defer = false;
    const uint32_t next_i = wf_pp_exec_mac_soa(ctx, mid, src_k,""", """    ctx->need_defer = false;
    const bool own_line = src_k == ctx->p2->src_k;
    const uint32_t sv_top = ctx->top_in_i;
    const uint32_t sv_soff = ctx->inv_soff;
    const uint32_t sv_cursor = ctx->p2->dl_cursor;
    const uint32_t sv_last = ctx->p2->last_soff;
    ctx->top_in_i = own_line ? in_i : sv_top;
    ctx->inv_soff = own_line ? UINT32_MAX : sv_soff;
    const uint32_t next_i = wf_pp_exec_mac_soa(ctx, mid, src_k,""")
    rep("""    ctx->out_k = sv_k;
    ctx->out_d = sv_d;
    ctx->out_n = sv_n;""", """    ctx->top_in_i = sv_top;
    ctx->inv_soff = own_line ? sv_soff : ctx->inv_soff;
    ctx->p2->dl_cursor = own_line ? sv_cursor : ctx->p2->dl_cursor;
    ctx->p2->last_soff = own_line ? sv_last : ctx->p2->last_soff;
    ctx->out_k = sv_k;
    ctx->out_d = sv_d;
    ctx->out_n = sv_n;""")
    rep("if (ctx->active_cnt == 0u && !ctx->p2->is_eof)\n            {\n                ctx->need_defer = true;\n            }\n            else if (ctx->out_n < out_cap)",
        "if (ctx->active_cnt == 0u && !ctx->p2->is_eof && src_k == ctx->p2->src_k && src_end == ctx->p2->count)\n            {\n                ctx->need_defer = true;\n            }\n            else if (ctx->out_n < out_cap)")
    # Later main finds the place of a macro's name itself (wf_pp_place_of).
    own_places = "static uint32_t wf_pp_place_of(" in s
    keep = rep
    def rep(a, b):
        if not own_places:
            keep(a, b)
    # A line that no token near a macro shows is a line before it, not the file's first.
    rep("""    if (!found && out_n > start_count)
    {
        const uint32_t lb =""", """    // Or the last token before it that has a place: among those that were read, or that were written.
    for (uint32_t bi = in_i; bi != 0u && in_i - bi < 64u && !found; bi -= 1u)
    {
        const uint8_t pk = src_k[bi - 1u];
        const uint32_t pd = src_d[bi - 1u];
        found = (pk == WF_TOK_STR || (pk >= WF_TOK_LPAREN && pk <= WF_TOK_INC)) && pd >= eng->cur_src_start && pd < eng->cur_src_end;
        res = found ? (pd > *last_soff ? pd : *last_soff) : res;
        *last_soff = res;
    }
    if (!found && out_n > start_count)
    {
        const uint32_t lb =""")
    rep("""    WfPhase2State* const st = &eng->pp_p2_state;
    if (BUSTER_UNLIKELY(!st->inited))
""", """    WfPhase2State* const st = &eng->pp_p2_state;
    st->out_n = out_n; // where wf_pp_resolve_inv_soff looks for the last token with a place
    if (BUSTER_UNLIKELY(!st->inited))
""")
    # A macro that only leads to a __LINE__ takes the line of the token behind it, or the file's first.
    rep("""static inline uint32_t wf_pp_resolve_inv_soff(
    const WfEngine* eng, const WfTile* tile, uint32_t start_count,
""", r"""// Whether a token's data is its place in the current file.
static inline bool wf_pp_token_has_place(const WfEngine* eng, uint8_t kind, uint32_t data)
{
    return (kind == WF_TOK_STR || (kind >= WF_TOK_LPAREN && kind <= WF_TOK_INC)) && data >= eng->cur_src_start && data < eng->cur_src_end;
}

// The place of token i of n, a macro's name that intern recorded no place for, since it didn't know yet that the macro has a __LINE__. It is
// looked for in front of the next token that has a place, or of the end of what is read, down to the last token that has one or to `least`.
// UINT32_MAX if it isn't there.
BUSTER_WF_COLD
static __attribute__((noinline)) uint32_t wf_pp_name_place_cold(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t i, uint32_t n, uint32_t least)
{
    const uint8_t* const src = eng->src;
    const uint32_t id = datas[i];
    const uint8_t* const name = wf_ident_ptr(eng, id);
    const uint32_t bytes = eng->ident_str_len[id];
    uint32_t before = i;
    while (before != 0u && i - before < 64u && !wf_pp_token_has_place(eng, kinds[before - 1u], datas[before - 1u]))
    {
        before -= 1u;
    }
    uint32_t behind = i + 1u;
    uint32_t skip = 0u; // the same name again, on the way back
    while (behind < n && !wf_pp_token_has_place(eng, kinds[behind], datas[behind]))
    {
        skip += kinds[behind] == WF_TOK_MACRO_IDENT && datas[behind] == id ? 1u : 0u;
        behind += 1u;
    }
    const uint64_t first = before != 0u && i - before < 64u ? datas[before - 1u] + 1u : least;
    const uint64_t read = eng->lex_pos > eng->cur_src_start && eng->lex_pos < eng->cur_src_end ? eng->lex_pos : eng->cur_src_end;
    uint32_t place = UINT32_MAX;
    for (uint64_t p = behind < n ? datas[behind] : read; p > first && place == UINT32_MAX;)
    {
        p -= 1u;
        const bool found = src[p] == name[0] && memcmp(src + p, name, bytes) == 0 && wf_ident_char_lut[src[p + bytes]] == 0u &&
                           (p == eng->cur_src_start || wf_ident_char_lut[src[p - 1u]] == 0u);
        place = found && skip == 0u ? (uint32_t)p : UINT32_MAX;
        skip -= found && skip != 0u ? 1u : 0u;
    }
    return place;
}
static inline uint32_t wf_pp_resolve_inv_soff(
    const WfEngine* eng, const WfTile* tile, uint32_t start_count,
""")
    rep("""    if (!found && in_i + 1u < src_end)
""", """    if (!found && src_k[in_i] == WF_TOK_MACRO_IDENT && src_k[in_i + 1u] != WF_TOK_LPAREN)
    {
        const uint32_t place = wf_pp_name_place_cold(eng, src_k, src_d, in_i, src_end, *last_soff);
        found = place != UINT32_MAX;
        res = found ? place : res;
        *last_soff = found && place > *last_soff ? place : *last_soff;
    }
    if (!found && in_i + 1u < src_end)
""")
    rep("""            soff = datas[ti];
        }
""", """            soff = datas[ti];
        }
        else if (si != 0u && kinds[ti] == WF_TOK_MACRO_IDENT && ti + 1u < count && kinds[ti + 1u] == WF_TOK_LPAREN && wf_pp_token_has_place(eng, kinds[ti + 1u], datas[ti + 1u]))
        {
            soff = datas[ti + 1u];
        }
""")
    # And they forget what a parameter becomes in an argument that a nested call drops: its mistakes, and the parentheses that it brings.
    keep("""                if (BUSTER_UNLIKELY(va_out != NULL) && wf_pp_mark_nested_params_cold(""", """                for (uint32_t ck = i + 2u; ck + 1u < ai; ck += 1u) ok = ok && !(cur->kind[ck] == WF_TOK_PP_PARAM && cur->kind[ck + 1u] == WF_TOK_LPAREN);
                if (!ok) break;
                if (wf_pp_mark_nested_params_cold(""")
    keep("va_out == NULL) && n == 0u && is_func)", "va_out == NULL) && n == 0u && is_func && nested_pmask == 0u)")
    open(p,'w').write(s)
p=t+'/src/buster/app/drivers.flags'; s=open(p).read().split('\n')
s=[l.replace(' -Wl,-e,wf_cc_start','') if l.startswith('buster-cc link') else l for l in s]
open(p,'w').write('\n'.join(s))
