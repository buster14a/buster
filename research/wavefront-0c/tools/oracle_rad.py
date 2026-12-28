import sys,os,re,subprocess
S='/tmp/claude-0/s/744440734721/scratchpad'; clang=sys.argv[1]; c=sys.argv[2]; A=S+'/args'
r=lambda e:[x.decode() for x in open(f'{A}/{c}.{e}','rb').read().split(b'\0')[:-1]]; fl,un=r('flags'),r('units'); cwd=open(f'{A}/{c}.cwd').read()
src=open(S+'/tools/oracle_headers.py').read(); ns={}; i=src.index('T=re.compile'); j=src.index('def one(u)'); k=src.index('def isfn'); l=src.index('with ThreadPoolExecutor')
exec('import re\n'+src[i:j]+src[k:l],ns); T,isfn,defs=ns['T'],ns['isfn'],ns['defs']; W=re.compile(r'[A-Za-z_]\w*')
t=subprocess.run([clang]+[f for f in fl if f!='-c']+['-E','-dD']+un,cwd=cwd,capture_output=True,text=True,errors='replace').stdout
sysp=lambda p:p.startswith('/usr/'); items=[]; cur=[]; d=0; org=False; mac={}; cu=''; own=set(); pre=False
for ln in t.split('\n'):
    m=re.match(r'# (\d+) "([^"]*)"',ln)
    if m: cu=m.group(2); pre=cu.startswith('<'); (own.add(cu) if not sysp(cu) and not pre else 0); continue
    main=not sysp(cu)
    m=re.match(r'#\s*define\s+(\w+)(.*)',ln)
    if m:
        if pre: pass
        elif not main: mac[m.group(1)]=ln
        else: mac.pop(m.group(1),None)
        continue
    m=re.match(r'#\s*undef\s+(\w+)',ln)
    if m:
        if not main: mac.pop(m.group(1),None)
        continue
    if ln.startswith('#') or not ln.strip(): continue
    if not cur: org=main
    org=org or main
    for w in T.findall(ln):
        cur.append(w)
        if w in ('{','(','['): d+=1
        elif w in ('}',')',']'): d-=1
        if d==0 and (w==';' or (w=='}' and isfn(cur))): items.append((org,cur)); cur=[]; org=main
    if cur: cur.append('\n')
need=set(); inc=set()
for f in own:
    p=os.path.join(cwd,f); x=open(p,errors='replace').read(); inc|=set(re.findall(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]',x,re.M))|{'freetype/freetype.h','ft2build.h'}; need|=set(W.findall(re.sub(r'/\*.*?\*/|//[^\n]*',' ',x,flags=re.S)))
for o,k in items:
    if o: need|={w for w in k if W.match(w)}
H=[k for o,k in items if not o]; D=[defs(k) for k in H]; I=[{w for w in k if W.match(w)} for k in H]; M={}; ok=[False]*len(H); ch=True
while ch:
    ch=False
    for n,ln in mac.items():
        if n in need and n not in M: M[n]=ln; need|=set(W.findall(ln)); ch=True
    for q in range(len(H)-1,-1,-1):
        if not ok[q] and D[q]&need: ok[q]=True; need|=I[q]; ch=True
out=f'{S}/hdro/{c}.env'; os.makedirs(out,exist_ok=True)
for h in inc:
    if not (h.startswith('freetype') or h.startswith('ft2') or os.path.exists('/usr/include/'+h) or os.path.exists('/usr/include/x86_64-linux-gnu/'+h) or os.path.exists('/usr/lib/clang/23/include/'+h) or os.path.exists('/usr/include/freetype2/'+h)): continue
    p=f'{out}/empty/{h}'; os.makedirs(os.path.dirname(p),exist_ok=True); open(p,'w').write('')
open(out+'/prelude.h','w').write('\n'.join(' '.join(H[q]) for q in range(len(H)) if ok[q])+'\n'+'\n'.join(v for n,v in mac.items() if n in M)+'\n')
nf=[]; sk=False
for f in fl:
    if sk: sk=False; continue
    if f=='-isystem': sk=True; continue
    if f.startswith('-I/usr'): continue
    nf.append(f)
nf+=['-isystem',out+'/empty','-include',out+'/prelude.h']
open(f'{A}_h/{c}env.flags','wb').write(b''.join(x.encode()+b'\0' for x in nf)); open(f'{A}_h/{c}env.units','wb').write(b''.join(x.encode()+b'\0' for x in un)); open(f'{A}_h/{c}env.cwd','w').write(cwd)
print(c,'system items',len(H),'needed',sum(ok),'system macros',len(mac),'needed',len(M),'prelude bytes',os.path.getsize(out+'/prelude.h'))
