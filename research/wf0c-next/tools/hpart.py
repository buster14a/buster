#!/usr/bin/env python3
# hpart.py BUILD ROW...: a RAD unit cut before its first .c include: what all the headers cost (system and own), by stage and by function
import subprocess,sys,re,collections,os,importlib.util
W=os.environ['WF_SCRATCH']; b=sys.argv[1]
sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
src=open(W+'/tools/stages.py').read(); i=src.index('def stage(n):'); j=src.index('A=collections'); ns={'re':re}; exec(src[i:j],ns); stage=ns['stage']
def rd(c,e): return open(f'{W}/args/{c}.{e}','rb').read()
CC=f'{W}/bin/{b}/buster-cc'
def cyc(v): return 0.19*v[0]+43*v[4]
def count(o,args,cwd):
    if os.path.exists(o): os.remove(o)
    return subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',CC]+args,cwd=cwd,capture_output=True).returncode
def st(o):
    g,t=m.load(CC,o); S=collections.Counter()
    for n,v in g.items(): S[stage(n)]+=cyc(v)
    return g,t,S
for c in sys.argv[2:]:
    fl=[x.decode() for x in rd(c,'flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd(c,'units').split(b'\0')[:-1]]; cwd=rd(c,'cwd').decode() or '.'
    u=os.path.join(cwd,un[0]); t=open(u).read(); k=re.search(r'^#include "[^"]*\.c"',t,re.M).start(); depth=0
    head=t[:k]; open_if=len(re.findall(r'^#\s*if',head,re.M))-len(re.findall(r'^#\s*endif',head,re.M))
    f=os.path.join(os.path.dirname(u),'wf_head_only.c'); open(f,'w').write(head+'\n#endif'*open_if+'\nint wf_x;\n')
    e=count(f'{W}/out/{b}.head{c}',fl+[f,'-o',f'/dev/shm/yh{c}.o'],cwd); os.remove(f)
    if not os.path.exists(f'{W}/out/{b}.full{c}'): count(f'{W}/out/{b}.full{c}',fl+[un[0],'-o',f'/dev/shm/y{c}.o'],cwd)
    g,t1,S=st(f'{W}/out/{b}.head{c}'); g2,t2,S2=st(f'{W}/out/{b}.full{c}'); T=cyc(t2)
    print(c,'exit',e,'headers %.2f of %.2f Mcy = %.1f%%:'%(cyc(t1)/1e6,T/1e6,100*cyc(t1)/T),', '.join('%s %.1f'%(s,100*x/T) for s,x in S.most_common(7)))
    L=sorted(((cyc(v),n,v) for n,v in g.items()),reverse=True)[:40]
    print('    '+', '.join('%s %.2f(%dK %.1fK)'%(n.replace('wf_','').replace('_cold',''),100*x/T,v[0]/1e3,v[4]/1e3) for x,n,v in L))
