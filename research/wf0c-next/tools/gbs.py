#!/usr/bin/env python3
# gbs.py RES ARM...: throughput of each row: bytes of its .c files, and of all text that is read (headers too, as often as they are read), over the median wall time of the arms in RES
import subprocess,re,os,sys,collections,statistics as st,concurrent.futures as cf,json
W='/root/w'; K=W+'/out/gbs.json'
def text(c,un,fl,cwd,tag):
    o='/dev/shm/gbs.%s'%tag; subprocess.run(['strace','-e','trace=mmap,openat,read,pread64','-o',o,W+'/bin/x6/buster-cc']+fl+un+(['-o','/dev/shm/ob/g%s.o'%tag] if cwd or len(un)==1 else []),cwd=cwd or '/dev/shm/ob',capture_output=True)
    f={}; t=0
    for l in open(o):
        m=re.match(r'openat\([^,]*, "([^"]*)", ([^)]*)\).*= (\d+)',l)
        if m: f[m[3]]=(m[1],m[2]); continue
        m=re.match(r'mmap\(\S+ (\d+), \S+ \S+ (\d+), 0\) = 0x',l)
        if m:
            if m[2] in f and 'O_RDONLY' in f[m[2]][1]: t+=int(m[1])
            continue
        m=re.match(r'p?read(64)?\((\d+),.*= (\d+)$',l)
        if m and m[2] in f and 'O_RDONLY' in f[m[2]][1]: t+=int(m[3])
    os.unlink(o); return t
R=collections.defaultdict(lambda:collections.defaultdict(list))
for l in open(sys.argv[1]):
    p=l.split()
    if len(p)>=11: R[p[0]][p[2]].append(float(p[4]))
S=json.load(open(K)) if os.path.exists(K) else {}
for row in R:
    if row in S: continue
    c,_,s=row.partition(':'); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read(); fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or None
    if s:
        un=un[::int(s)]
        with cf.ThreadPoolExecutor(4) as ex: a=sum(ex.map(lambda iu:text(c,[iu[1]],fl,cwd,'%s%d'%(c,iu[0])),enumerate(un)))
    else: a=text(c,un,fl,cwd,c)
    S[row]=(sum(os.path.getsize(os.path.join(cwd or '/',u)) for u in un),a)
json.dump(S,open(K,'w')); arms=sys.argv[2:]
print('%-12s %9s %9s'%('row','.c MB','all MB')+''.join('   %s: %7s %6s %6s'%(a,'ms','.c','all') for a in arms))
for row in R:
    m,a=S[row]; print('%-12s %9.2f %9.2f'%(row,m/1e6,a/1e6)+''.join('   %s  %7.2f %6.2f %6.2f'%(' ',st.median(R[row][x])/1e6,m/st.median(R[row][x]),a/st.median(R[row][x])) for x in arms))
