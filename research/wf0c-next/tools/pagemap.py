#!/usr/bin/env python3
# pagemap.py BIN(-g) ARGS...: every 4 KiB page a compile touches outside its image, huge pages off, with the engine's table that it belongs to
import sys,subprocess,re,glob,bisect,collections,os
W=os.environ['WF0C']; NT=W+'/nothp'; PERF=glob.glob('/usr/lib/linux-tools/*/perf')[0]
g=subprocess.run(['gdb','-q','-batch','-ex','set pagination off','-ex','set print repeats 0','-ex','set print elements 4','-ex','set max-value-size unlimited','-ex','set startup-with-shell off','-ex','set disable-randomization on','-ex','catch syscall exit_group','-ex','run','-ex','ptype /o struct WfEngine','-ex','echo ====\\n','-ex','p/x (long)&wf_cc_front.eng','-ex','p wf_cc_front.eng','-ex','p *wf_cc_front.eng.tile','-ex','p *wf_cc_front.eng.lazy_tile','--args']+sys.argv[1:],capture_output=True,text=True).stdout
T=[]
flat=g[g.index('===='):]
for m in re.finditer(r'(\w+) = (?:\([^()]*(?:\([^()]*\))?[^()]*\) )?(0x[0-9a-f]+)',flat): T.append((int(m.group(2),16),m.group(1)))
off=[(int(m.group(1)),int(m.group(2)),m.group(3).strip()) for m in re.finditer(r'/\*\s+(\d+)\s+\|\s+(\d+) \*/\s{4}(\S.*?);',g[:g.index('====')])]
base=int(re.search(r'\$\d+ = (0x[0-9a-f]+)',flat).group(1),16)
T=sorted(set(t for t in T if t[0]>0x700000 and not t[1].isdigit())); A=[t[0] for t in T]
P=collections.Counter()
subprocess.run([PERF,'record','-q','-e','page-faults','-c','1','-d','-o','/dev/shm/tp','setarch','-R',NT]+sys.argv[1:],capture_output=True)
for l in subprocess.run([PERF,'script','-i','/dev/shm/tp','-F','comm,addr,ip,sym'],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)>2 and p[0].startswith(os.path.basename(sys.argv[1])[:15]): P[(int(p[1],16)>>12)]=p[-1]
s=subprocess.run(['setarch','-R','strace','-e','trace=madvise,process_madvise',NT]+sys.argv[1:],capture_output=True,text=True).stderr
for l in s.split('\n'):
    if 'POPULATE_WRITE' in l:
        for a,n in re.findall(r'iov_base=(0x[0-9a-f]+), iov_len=(\d+)',l) or re.findall(r'madvise\((0x[0-9a-f]+), (\d+)',l):
            for q in range(int(a,16)>>12,(int(a,16)+int(n)+4095)>>12): P[q]='populate'
R=collections.OrderedDict(); n=0
for p in sorted(P):
    if p<0x700: continue
    a=p<<12; n+=1
    if base<=a<base+(off[-1][0]+off[-1][1] if off else 0): name='WfEngine: '+next((n for o,z,n in off if o<=a+4095-base and a-base<o+z),'?')
    elif a>=0x7ffffff00000: name='stack'
    else:
        i=bisect.bisect_right(A,a+4095)-1; name=T[i][1] if i>=0 and a-A[i]<(64<<20) else '?'
        j=i; also=[]
        while j>0 and A[j]>=a and len(also)<3: also.append(T[j][1]); j-=1
        if len(also)>1: name='+'.join(sorted(set(also)))
    R.setdefault(name,[]).append(P[p])
print(n,'pages outside the image')
for k,v in sorted(R.items(),key=lambda x:-len(x[1])): print('%4d  %-46s %s'%(len(v),k,' '.join('%s:%d'%x for x in collections.Counter(v).most_common(4))))
