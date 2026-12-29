# whole.py BASE NEW DIR: of the programs that mfuzz saved in DIR and both builds take, who has the whole token stream of all files as clang or
# gcc does? "other numbers" is right but for a line number. A program with an invalid ## has no right answer, and a few others get none, since
# clang -E writes `u8 "x"` as one token.
import re,subprocess,sys,os,collections
base,new=(os.path.realpath(x) for x in sys.argv[1:3])
def toks(t):
    # Without places and kinds; and a batch prints what a header itself declares only once.
    return re.sub(rb'(?<!\S)\d+:',b'',b' '.join(re.sub(rb'@\d+',b'',t).split()).replace(b'77:extern 68:int 1:declared ;',b'')).split()
mask=lambda t:[re.sub(rb'\d+',b'N',x) for x in t]
def out(b,fs,d): 
    r=subprocess.run([b,'-c']+fs,cwd=d,capture_output=True); return r.returncode,toks(r.stdout)
K=collections.defaultdict(list)
for d in sorted(os.path.join(sys.argv[3],x) for x in os.listdir(sys.argv[3]) if x.startswith('bad')):
    fs=sorted(f for f in os.listdir(d) if re.match(r'p\d\.c$',f))
    (ra,a),(rb,b)=out(base,fs,d),out(new,fs,d)
    if ra!=rb: K['OTHER EXIT CODES: %d and %d'%(ra,rb)].append(d); continue
    if ra: K['refused by both'].append(d); continue
    c={}; paste=False; slow=False
    for cc in ('clang','gcc'):
        c[cc]=[]
        for f in fs:
            try: r=subprocess.run([cc,'-w','-E','-P',f],cwd=d,capture_output=True,timeout=10)
            except subprocess.TimeoutExpired: slow=True; continue
            paste|=r.returncode!=0
            open(d+'/clang.c','wb').write(r.stdout); c[cc]+=out(new,['clang.c'],d)[1]
    if slow: K['clang or gcc takes too long'].append(d); continue
    def v(t):
        # the same tokens, and each line number is one of the two compilers'
        o=[c[k] for k in ('clang','gcc') if len(c[k])==len(t) and mask(c[k])==mask(t)]
        if not o: return 'other tokens'
        return 'right' if all(any(z[i]==x for z in o) for i,x in enumerate(t)) else 'other numbers'
    K[('invalid paste: ' if paste else '')+'base %s, new %s'%(v(a),v(b))].append(d)
for k,x in sorted(K.items(),key=lambda x:-len(x[1])): print(len(x),k,'|',' '.join(x[:6]))
