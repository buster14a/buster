# Run in a scratch tree at cc8003d3: puts one branch on the number of an argument list's expressions at the start of each direct, planned and full call.
# Built with line numbers and counted (tools/run.sh count), tools/branches.py says how often that branch is mispredicted.
import re
P='''
// EXPERIMENT: how many arguments of the list behind the `(` at lp are neither one token nor `p->f`, without a branch, and then one branch on it
static inline __attribute__((always_inline)) void cz_one(const WfEngine* eng, uint32_t lp)
{
    const WfTile* const t = eng->tile; const uint32_t s = lp + 1u;
    const __m512i k = _mm512_loadu_si512((const void*)(t->kind + s)); const __m512i d = _mm512_loadu_si512((const void*)(t->paren_depth + s));
    const uint8_t in = t->paren_depth[lp];
    const uint64_t close = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_RPAREN)) & _mm512_cmpeq_epi8_mask(d, _mm512_set1_epi8((char)(in - 1u)));
    const uint64_t inside = close ^ (close - 1u);
    const uint64_t seps = ((_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_COMMA)) & _mm512_cmpeq_epi8_mask(d, _mm512_set1_epi8((char)in))) | close) & inside;
    const uint64_t begins = (seps << 1) | 1u;
    const uint64_t single = seps & (begins << 1);
    const uint64_t member = seps & (begins << 3) & (_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_ARROW)) << 2) & (_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_IDENT)) << 3);
    const uint32_t others = (uint32_t)_mm_popcnt_u64(seps & ~(single | member) & ~(uint64_t)(seps & 1u));
    if (others == 0u) { __asm__ volatile("# none"); }
    else if (others == 1u) { __asm__ volatile("# one"); }
    else if (others == 2u) { __asm__ volatile("# two"); }
    else { __asm__ volatile("# more"); }
}
'''
f='src/buster/compiler/lower.c'; s=open(f).read()
def rp(a,b,n=1):
    global s
    assert s.count(a)==n,(s.count(a),a[:100]); s=s.replace(a,b)
rp('''    uint32_t nl_idx = 0xffu;
    bool multi = false;
    p += 2u;
''','''    uint32_t nl_idx = 0xffu;
    bool multi = false;
    p += 2u;
    cz_one(eng, p - 1u);
''')
rp("            uint32_t q = lparen + 1u;\n            uint32_t extra = 0u;\n","            uint32_t q = lparen + 1u;\n            uint32_t extra = 0u;\n            cz_one(eng, lparen);\n")
open(f,'w').write(s)
f='src/buster/compiler/lower_c17.c'; s=open(f).read()
i=s.index('static WfVal wf_emit_call_full_cold('); m=re.search(r'\)\n\{\n',s[i:]); s=s[:i+m.end()]+"    cz_one(eng, lparen_pos);\n"+s[i+m.end():]
i=s.rindex('\n\n',0,i)+1; s=s[:i]+P+s[i:]; open(f,'w').write(s)
