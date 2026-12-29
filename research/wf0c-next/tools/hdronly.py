#!/usr/bin/env python3
# hdronly.py BUILD ROW...: a unit with only the system headers that a row's unit opens, in their order; its counts by stage, beside the row's
import subprocess,sys,re,collections,os,importlib.util,bisect
W=os.environ['WF_SCRATCH']; b=sys.argv[1]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
src=open(W+'/tools/stages.py').read(); i=src.index('def stage(n):'); j=src.index('A=collections'); ns={'re':re}; exec(src[i:j],ns); stage=ns['stage']
def rd(c,e): return open(f'{W}/args/{c}.{e}','rb').read()
CC=f'{W}/bin/{b}/buster-cc'
def count(o,args,cwd):
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+args,cwd=cwd,capture_output=True)
    return r.returncode
def cyc(v): return 0.19*v[0]+43*v[4]
for a in sys.argv[2:]:
    c,_,k=a.partition(':'); fl=[x.decode() for x in rd(c,'flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd(c,'units').split(b'\0')[:-1]]; cwd=rd(c,'cwd').decode() or '.'
    cwd=os.path.join(W,cwd) if cwd=='.' else cwd
    u=un[int(k)] if k else un[0]
    # the top-level system includes are the /usr files whose includer is no /usr file: asked of clang -H, with the unit's own flags
    r=subprocess.run(['clang','-H','-fsyntax-only','-w','-ferror-limit=0']+[x for x in fl if x!='-c']+[u],cwd=cwd,capture_output=True,text=True)
    fs=collections.OrderedDict(); st=[]
    for l in r.stderr.split('\n'):
        q=re.match(r'^(\.+) (.*)$',l)
        if q:
            d=len(q.group(1)); st=st[:d-1]+[q.group(2)]
            if q.group(2).startswith('/usr') and not any(x.startswith('/usr') for x in st[:-1]): fs[q.group(2)]=1
    f=f'/dev/shm/hh/only_{c}{k}.c'; open(f,'w').write('#define _GNU_SOURCE\n'+''.join('#include <%s>\n'%re.sub(r'^/usr/(lib/clang/23/include|include/x86_64-linux-gnu|include)/','',x) for x in fs))
    print(a,'headers',len(fs),'KB',sum(os.path.getsize(x) for x in fs)//1024,'exit',count(f'{W}/out/{b}.only{c}{k}',fl+[f,'-o',f'/dev/shm/y{c}{k}.o'],cwd),count(f'{W}/out/{b}.full{c}{k}',fl+[u,'-o',f'/dev/shm/y{c}{k}.o'],cwd))
    g,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.only{c}{k}'); g2,t2=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.full{c}{k}')
    S=collections.Counter()
    for n,v in g.items(): S[stage(n)]+=cyc(v)
    F=collections.Counter()
    for n,v in g2.items(): F[stage(n)]+=cyc(v)
    print('   unit %.2f Mcy (0.19 ins + 43 misp), headers alone %.2f = %.1f%%:'%(cyc(t2)/1e6,cyc(t)/1e6,100*cyc(t)/cyc(t2)),', '.join('%s %.1f'%(s,100*x/cyc(t2)) for s,x in S.most_common(8)))
    print('   the unit by stage:',', '.join('%s %.1f'%(s,100*x/cyc(t2)) for s,x in F.most_common(9)))
