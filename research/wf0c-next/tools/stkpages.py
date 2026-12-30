#!/usr/bin/env python3
# stkpages.py BUILD CORPUS N: stack pages that one process a file touches (page faults with an address on the stack), over every N-th file; and all page faults
import sys,subprocess,glob,os,collections
W='/root/w'; b,c,N=sys.argv[1],sys.argv[2],int(sys.argv[3]); PERF=glob.glob('/usr/lib/linux-tools/*/perf')[0]
f=[x.decode() for x in open(W+f'/args/{c}.flags','rb').read().split(b'\0')[:-1]]; u=[x.decode() for x in open(W+f'/args/{c}.units','rb').read().split(b'\0')[:-1]][::N]; S=[];A=[]
for x in u:
    subprocess.run([PERF,'record','-q','-e','page-faults','-c','1','-d','-o','/dev/shm/stp','setarch','-R',W+f'/bin/{b}/buster-cc']+f+[x,'-c','-o','/dev/shm/stp.o'],capture_output=True)
    o=subprocess.run([PERF,'script','-i','/dev/shm/stp','-F','comm,addr'],capture_output=True,text=True).stdout.split('\n'); s=set(); n=0
    for l in o:
        p=l.split()
        if len(p)>=2 and p[0].startswith('buster-cc'):
            n+=1; a=int(p[1],16)
            if a>=0x7ffffff00000: s.add(a>>12)
    S.append(len(s)); A.append(n)
print(b,c,len(u),'files: stack pages %.2f (most %d), page faults %.1f'%(sum(S)/len(S),max(S),sum(A)/len(A)), dict(sorted(collections.Counter(S).items())))
