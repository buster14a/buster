#!/usr/bin/env python3
# windows.py BIN CORPUS UNIT: the 64 KiB windows of the image that one process touches, and the code and constants in each
import sys,os,subprocess,bisect,collections
W=os.environ['WF0C']; b,c,u=sys.argv[1],sys.argv[2],int(sys.argv[3]); r=lambda e:[x.decode() for x in open(f'{W}/args/{c}.{e}','rb').read().split(b'\0')[:-1]]
S=sorted((int(p[0],16),p[2],p[1]) for p in (l.split() for l in subprocess.run(['nm','-n','--defined-only',b],capture_output=True,text=True).stdout.split('\n')) if len(p)==3)
A=[s[0] for s in S]; P=W+'/sde/pinkit/pin -t '+W+'/pin2/obj-intel64/'; o='/dev/shm/wi'; e=min(s[0] for s in S if s[2] in 'bB' and s[0]>1<<20); os.makedirs('/dev/shm/wi.d',exist_ok=True)
for t,x in (('pmu.so -model 0',''),(f'lines.so -lo 0x200000 -hi {e}','')):
    f=o+t[0]; os.path.exists(f) and os.remove(f); subprocess.run((P+t.split()[0]+' '+' '.join(t.split()[1:])+f' -o {f} --').split()+[b]+r('flags')+[r('units')[u]],capture_output=True,cwd='/dev/shm/wi.d')
G=collections.defaultdict(lambda:collections.OrderedDict())
def add(a,k):
    i=bisect.bisect_right(A,a)-1; d=G[a>>16]; d.setdefault(k+S[i][1],0); d[k+S[i][1]]+=1
for l in open(o+'p'): add(int(l.split()[0],16),'')
for l in open(o+'l'): add(int(l.split()[0],16),'*')
for w in sorted(G): print('%x %4d lines/blocks, %3d symbols: %s'%(w<<16,sum(G[w].values()),len(G[w]),' '.join(sorted(G[w],key=lambda k:-G[w][k])[:int(os.environ.get("TOP","9"))])))
