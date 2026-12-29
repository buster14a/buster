#!/usr/bin/env python3
# ftf.py BUILD ROW:STEP...: every page fault of a process a file, by ftrace's page_fault_user, by 64 KiB window of the image and by region
import os,sys,subprocess,re,collections,bisect
W=os.environ['WF_SCRATCH']; T='/sys/kernel/tracing'
def w(f,s): open(f'{T}/{f}','w').write(s)
b=f'{W}/bin/{sys.argv[1]}/buster-cc'; sec=[]
for l in subprocess.run(['readelf','-SW',b],capture_output=True,text=True).stdout.split('\n'):
    m=re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+([0-9a-f]{16})\s+\S+\s+([0-9a-f]+)',l)
    if m and int(m.group(2),16): sec.append((int(m.group(2),16),int(m.group(3),16),m.group(1)))
def reg(a):
    if a>=0x7ff000000000: return 'stack'
    for s,z,n in sec:
        if s<=a<s+z and n not in('.tbss',): return n if n!='.bss' else 'bss +%dM'%((a-s)>>21<<1)
    return 'image gap' if a<0x800000 else 'mmap'
w('events/exceptions/page_fault_user/enable','0'); w('trace',''); w('buffer_size_kb','4096'); w('tracing_on','1')
for x in sys.argv[2:]:
    c,_,st=x.partition(':'); st=int(st or 1); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[y.decode() for y in rd('flags').split(b'\0')[:-1]]; un=[y.decode() for y in rd('units').split(b'\0')[:-1]][::st]; cwd=rd('cwd').decode() or None
    R=collections.Counter(); P=collections.Counter(); n=0
    for u in un:
        w('trace',''); w('events/exceptions/page_fault_user/enable','1')
        subprocess.run([b]+fl+[u,'-o','/dev/shm/ftf.o'],capture_output=True,cwd=cwd); w('events/exceptions/page_fault_user/enable','0'); n+=1
        for l in open(f'{T}/trace'):
            m=re.match(r'\s*(\S+)-\d+ .*address=(0x[0-9a-f]+) ip=(0x[0-9a-f]+)',l) or re.match(r'\s*(\S+)-\d+ .*address=(\S+) ip=(\S+)',l)
            if m and m.group(1).startswith('buster-cc'):
                a=int(m.group(2),16) if m.group(2).startswith('0x') else 0; R[reg(a)]+=1
                if a<0x800000: P[a>>16]+=1
    print(f'== {c}: {n} units, {sum(R.values())/n:.1f} faults a unit: '+', '.join('%s %.1f'%(k,v/n) for k,v in R.most_common(14)))
    print('   image windows of 64 KiB: '+', '.join('%x0000 %.2f'%(k,v/n) for k,v in sorted(P.items())))
