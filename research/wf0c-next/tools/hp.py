#!/usr/bin/env python3
# hp.py BUILD ROW:STEP [LO HI]: with huge pages switched off for the process, the 4 KiB pages that a compile touches in [LO, HI) (hex, the engine's huge page in .bss by default), a process each
import os,sys,subprocess,re,collections
W=os.environ['WF_SCRATCH']; T='/sys/kernel/tracing'
def w(f,s): open(f'{T}/{f}','w').write(s)
b=f'{W}/bin/{sys.argv[1]}/buster-cc'; c,_,st=sys.argv[2].partition(':'); st=int(st or 1); lo=int(sys.argv[3],16) if len(sys.argv)>3 else 0x5200000; hi=int(sys.argv[4],16) if len(sys.argv)>4 else 0x5400000
rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read(); fl=[y.decode() for y in rd('flags').split(b'\0')[:-1]]; un=[y.decode() for y in rd('units').split(b'\0')[:-1]][::st]; cwd=rd('cwd').decode() or None
w('events/exceptions/page_fault_user/enable','0'); w('buffer_size_kb','8192'); w('tracing_on','1'); H=[]; A=[]; P=collections.Counter()
for u in un:
    w('trace',''); w('events/exceptions/page_fault_user/enable','1')
    subprocess.run([W+'/tools/nothp',b]+fl+[u,'-o','/dev/shm/ftf.o'],capture_output=True,cwd=cwd); w('events/exceptions/page_fault_user/enable','0'); s=set(); n=0
    for l in open(f'{T}/trace'):
        m=re.search(r'^\s*(\S+)-\d+ .*address=0x([0-9a-f]+)',l) or re.search(r'^\s*(\S+)-\d+ .*address=(\S+)',l)
        if m and m.group(1).startswith('buster-cc'):
            a=int(m.group(2),16) if re.fullmatch('[0-9a-f]+',m.group(2)) else 0; n+=1
            if lo<=a<hi: s.add(a>>12)
    H.append(len(s)); A.append(n)
    for p in s: P[p-(lo>>12)]+=1
H2=sorted(H); n=len(H); print(f'{c}: {n} processes; pages in the region: median {H2[n//2]}, mean {sum(H)/n:.1f}, at most {H2[-1]}; faults in all (no huge pages): mean {sum(A)/n:.1f}')
print('  processes by pages:',' '.join('%d-%d:%d'%(k*10,k*10+9,v) for k,v in sorted(collections.Counter(h//10 for h in H).items())))
print('  pages touched by most:',' '.join('%d:%.0f%%'%(p,100*v/n) for p,v in P.most_common(70)))
