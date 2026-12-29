#!/usr/bin/env python3
# messages.py BASE NEW DIRECTORY [FLAGS...]: the single files that mfuzz kept in DIRECTORY, by how their messages differ, and which mistake
# of a call clang has too. BASE is best a build of B with its known mistakes put right: the end of hook.py does that.
import collections, os, re, subprocess, sys
K=collections.Counter(); ex={}
def msgs(t):
    R=[]
    for l in t.split('\n'):
        m=re.match(r'(?:\./)?([ph]\d\.[ch]):(\d+)(?::\d+)?: (?:fatal )?error: (.*)',l)
        if m: R.append((m.group(1),int(m.group(2)),m.group(3)))
        elif 'compile failed' in l: R.append(('',0,l.split('): ',1)[-1]))
    return R
for d in sys.argv[3:4]:
    fl=sys.argv[4:]
    for b in sorted(os.listdir(d)):
        if not b.startswith('bad'): continue
        p=d+'/'+b; fs=sorted(x for x in os.listdir(p) if re.match(r'p\d\.c$',x)); e=[]
        if len(fs)>1: continue
        for x in sys.argv[1:3]: e.append(msgs(subprocess.run([x,'-c']+fl+fs+['-o','/dev/shm/m.o'],cwd=p,capture_output=True).stderr.decode('latin1')))
        if e[0]==e[1]: K['same']+=1; continue
        c=msgs(subprocess.run(['clang','-w','-fsyntax-only','-ferror-limit=0','-fmacro-backtrace-limit=1']+fl+fs,cwd=p,capture_output=True).stderr.decode('latin1'))
        args={(x[0],x[1]) for x in c if 'arguments provided to function-like' in x[2] or 'unterminated function-like' in x[2]}; anyl={(x[0],x[1]) for x in c}
        i=next((i for i,(x,y) in enumerate(zip(*e)) if x!=y),min(map(len,e))); a=e[0][i] if i<len(e[0]) else None; n=e[1][i] if i<len(e[1]) else None
        isarg=lambda m:m is not None and 'arguments provided to function-like' in m[2]
        if a and n and a[:2]==n[:2] and a[2].startswith('unexpected') and n[2].startswith('unexpected'): k='same line, both "unexpected", other words'
        elif isarg(n) and n[:2] in args and not (isarg(a) and a[:2]==n[:2]): k='new reports an argument mistake that clang has, B another message'+(' of the same line' if a and a[:2]==n[:2] else ' of another line or none')
        elif isarg(a) and a[:2] in args: k='B reports an argument mistake that clang has, new another message'+(' of the same line' if n and a[:2]==n[:2] else ' of another line or none')
        else: k='other: B line %s clang, new line %s clang'%('in' if a and a[:2] in anyl else 'not in','in' if n and n[:2] in anyl else 'not in')
        K[k]+=1; ex.setdefault(k,[]).append((len(open(p+'/p0.c').read()),b,a,n))
for k,v in K.most_common():
    print(v,k)
    for x in sorted(ex.get(k,[]))[:3]: print('      ',x[1],x[2],'<>',x[3])
