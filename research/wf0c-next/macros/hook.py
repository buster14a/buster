# hook.py TREE: makes TREE's buster-cc print every token behind macro expansion, and compile nothing. For scratch copies only.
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
        const bool punct = k >= WF_TOK_LPAREN && k <= WF_TOK_INC;
        if (punct && d >= eng->cur_src_start && d < eng->cur_src_end) printf("%s@%u ", b, d - eng->cur_src_start);
        else if (punct) printf("%s ", b);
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
if old in s:
    s=s.replace('wf_pp_parse_num_tok_cold(eng, bp + s, p - s, cur_off, fl)','wf_pp_parse_num_tok_cold(eng, bp + s, p - s, work != src + after_name ? UINT32_MAX - 4096u : cur_off, fl)')
    s=s.replace('&ck, bp + p, clen, cur_off)','&ck, bp + p, clen, work != src + after_name ? UINT32_MAX - 4096u : cur_off)')
    s=s.replace('uint64_t punct = (uint64_t)_mm512_mask_cmple_epu8_mask(lanes, _mm512_sub_epi8(kinds, vfirst), vspan);','uint64_t punct = (uint64_t)_mm512_mask_cmple_epu8_mask(lanes, _mm512_sub_epi8(kinds, vfirst), vspan) | (uint64_t)_mm512_mask_cmpeq_epi8_mask(lanes, kinds, _mm512_set1_epi8((char)WF_TOK_PP_STR)) | (uint64_t)_mm512_mask_cmpeq_epi8_mask(lanes, kinds, _mm512_set1_epi8((char)WF_TOK_PP_PASTE));')
    # and a `\\` that a splice leaves at the end of a line is no other splice.
    s=s.replace("c == '\\\\' && (q >= body_bytes || bp[q] == '\\n' || bp[q] == '\\r')","c == '\\\\' && q >= body_bytes")
    open(p,'w').write(s)
p=t+'/src/buster/app/drivers.flags'; s=open(p).read().split('\n')
s=[l.replace(' -Wl,-e,wf_cc_start','') if l.startswith('buster-cc link') else l for l in s]
open(p,'w').write('\n'.join(s))
