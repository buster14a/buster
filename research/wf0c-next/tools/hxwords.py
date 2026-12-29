#!/usr/bin/env python3
# hxwords.py OUT: the word table of compiler/header_index.c: C's keywords of up to eight bytes by their key, and the list of the longer ones
import re,random,sys
src=open('/home/user/buster/src/buster/compiler/intern.c').read()
i=src.index('static const char* const wf_keywords[BUSTER_WF_KW_COUNT]'); kw=re.findall(r'"([^"]+)"',src[i:src.index('};',i)])
j=src.index('static const uint8_t wf_kw_tok_kind[BUSTER_WF_KW_COUNT + 1u]'); kd=re.findall(r'WF_TOK_\w+',src[j:src.index('};',j)])[1:]
assert len(kw)==len(kd)==93,(len(kw),len(kd))
W={w:k for w,k in zip(kw,kd) if len(w)<=8}; L=[w for w in kw if len(w)>8]
M=(1<<64)-1
key=lambda w:int.from_bytes(w.encode(),'little')^len(w)
B=9; random.seed(7); t=0
while True:
    m=random.getrandbits(64)|1; t+=1; s={0}; ok=True
    for w in W:
        h=(key(w)*m&M)>>(64-B)
        if h in s: ok=False; break
        s.add(h)
    if ok: break
print('//',len(W),'words,',t,'tries;',len(L),'longer',file=sys.stderr)
E={(key(w)*m&M)>>(64-B):w for w in W}
out=['#define BUSTER_WF_HX_MULTIPLIER UINT64_C(0x%016x)'%m,'','static const uint64_t wf_hx_word_key[%du] __attribute__((aligned(64))) = {'%(1<<B)]
out+=['    [%d] = UINT64_C(0x%x), // %s'%(h,key(E[h]),E[h]) for h in sorted(E)]+['};','','static const uint8_t wf_hx_word_kind[%du] __attribute__((aligned(64))) = {'%(1<<B)]
l='    [0] = WF_TOK_IDENT,'
for h in sorted(E):
    x=' [%d] = %s,'%(h,W[E[h]])
    if len(l)+len(x)>146: out.append(l); l='   '
    l+=x
out+=[l,'};','','// The keywords of more than eight bytes.','static const char* const wf_hx_long_words[] = {']
l='   '
for w in L:
    x=' "%s",'%w
    if len(l)+len(x)>146: out.append(l); l='   '
    l+=x
out+=[l,'};']
open(sys.argv[1],'w').write('\n'.join(out)+'\n')
