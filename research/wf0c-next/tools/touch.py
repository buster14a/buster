#!/usr/bin/env python3
# touch.py BIN ARGS...: the 4 KiB pages that a compile touches with huge pages off: by faults and by its populate calls, by region of the address space
import sys,subprocess,re,glob,collections,os
W=os.environ['WF0C']; PERF=glob.glob('/usr/lib/linux-tools/*/perf')[0]; cmd=[W+'/nothp']+sys.argv[1:]
subprocess.run([PERF,'record','-q','-e','page-faults','-c','1','-d','-o','/dev/shm/tp']+cmd,capture_output=True)
P=set()
for l in subprocess.run([PERF,'script','-i','/dev/shm/tp','-F','addr'],capture_output=True,text=True).stdout.split('\n'):
    if l.strip(): P.add(int(l.split()[0],16)>>12)
s=subprocess.run(['strace','-e','trace=madvise,process_madvise']+cmd,capture_output=True,text=True).stderr; pop=set()
for l in s.split('\n'):
    if 'POPULATE_WRITE' not in l: continue
    R=re.findall(r'iov_base=(0x[0-9a-f]+), iov_len=(\d+)',l) or re.findall(r'madvise\((0x[0-9a-f]+), (\d+)',l)
    for a,n in R:
        for q in range(int(a,16)>>12,(int(a,16)+int(n)+4095)>>12): pop.add(q)
A=sorted(P|pop); G=[]
for p in A:
    if G and p-G[-1][1]<=16: G[-1][1]=p; G[-1][2]+=1
    else: G.append([p,p,1])
img=[p for p in A if p<0x65f]; anon=[p for p in A if p>=0x65f]
print('%d pages: image %d faults, anonymous %d pages = %d KiB (%d by populate)'%(len(A),len(img),len(anon),len(anon)*4,len([p for p in anon if p in pop])))
for a,b,n in G:
    if a>=0x65f: print('   %9x..%x  %4d of %d pages'%(a,b,n,b-a+1))
