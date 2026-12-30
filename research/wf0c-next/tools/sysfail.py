#!/usr/bin/env python3
# sysfail.py BUILD BASE: lets each system call of a compile fail once, by strace's injection, call by call, and all calls of a kind at once: the compile has to end with an
# error or with the same object as without, never by a signal, and never with another object and exit 0. BASE does the same, to show which are the build's own.
import subprocess,sys,os,re,collections,hashlib,concurrent.futures as cf
W='/root/w'; N,B=sys.argv[1:3]
def args(c): return [x.decode() for x in open(W+f'/args/{c}.flags','rb').read().split(b'\0')[:-1]],[x.decode() for x in open(W+f'/args/{c}.units','rb').read().split(b'\0')[:-1]]
lf,lu=args('lua33'); mf,mu=args('musl1336'); cf_,cu=args('ctest220')
CASES={'lua':(lf,[x for x in lu if x.endswith('lapi.c')]),'musl':(mf,[x for x in mu if x.endswith('unistd/read.c')]),'ctest':(cf_,cu[100:101]),'batch':(cf_,cu[40:46]),'date':(cf_,['/dev/shm/ovt/sf_date.c'])}
open('/dev/shm/ovt/sf_date.c','w').write('#include <stdio.h>\nconst char d[] = __DATE__;\nint main(void) { __asm__ volatile("pause"); printf("%s\\n", d); return 0; }\n')
ERR={'madvise':'EINVAL','mmap':'ENOMEM','munmap':'EINVAL','mprotect':'ENOMEM','getdents64':'EIO','fstat':'EIO','newfstatat':'EIO','lseek':'ESPIPE','pread64':'EIO','read':'EIO','write':'ENOSPC','writev':'ENOSPC','openat':'EMFILE','close':'EIO','faccessat':'EACCES','faccessat2':'EACCES','ftruncate':'ENOSPC','fallocate':'EOPNOTSUPP','unlink':'EIO','unlinkat':'EIO','rename':'EIO','prctl':'EINVAL','set_robust_list':'EINVAL','rseq':'EINVAL','brk':None,'clock_gettime':'EINVAL','process_madvise':'EPERM'}
def run(b,c,inj,tag):
    fl,u=CASES[c]; d=f'/dev/shm/sf/{b}.{c}.{tag}'; os.makedirs(d,exist_ok=True)
    o=['-o',d+'/x.o'] if len(u)==1 else []
    try: q=subprocess.run(['strace','-qq','-o','/dev/null' if inj else d+'/st']+(['-e','inject='+inj] if inj else [])+[f'{W}/bin/{b}/buster-cc']+fl+['-c']+u+o,cwd=d,capture_output=True,timeout=40)
    except subprocess.TimeoutExpired: subprocess.run(['rm','-rf',d]); return 'timeout','',''
    h=hashlib.sha256()
    for f in sorted(os.listdir(d)):
        if f.endswith('.o'): h.update(f.encode()+open(d+'/'+f,'rb').read())
    n=collections.Counter(l.split('(')[0] for l in open(d+'/st')) if not inj else None
    subprocess.run(['rm','-rf',d]); return q.returncode,h.hexdigest(),q.stderr.decode('latin1')[-160:].strip() if inj else n
J=[]; good={}
for b in (N,B):
    for c in CASES:
        rc,h,n=run(b,c,None,'ref'); good[b,c]=h; assert rc==0,(b,c,rc,n)
        for s,k in n.items():
            if s in ERR and ERR[s]:
                J+=[(b,c,f'{s}:error={ERR[s]}',s+'.all')]+[(b,c,f'{s}:error={ERR[s]}:when={i}',f'{s}.{i}') for i in (range(1,k+1) if k<=40 else sorted(set(range(1,25))|set(range(k-6,k+1))))]
R=collections.defaultdict(list)
def one(j):
    b,c,inj,tag=j; rc,h,e=run(b,c,inj,tag); return j,rc,h,e
with cf.ThreadPoolExecutor(3) as ex:
    for (b,c,inj,tag),rc,h,e in ex.map(one,J):
        k='same object' if rc==0 and h==good[b,c] else 'OTHER OBJECT, exit 0' if rc==0 else 'refused' if rc in (1,2) else f'ENDS WITH {rc}'
        R[b,k].append((c,tag,e))
for (b,k),v in sorted(R.items()):
    print(b,k,len(v)); 
    if k not in('same object','refused'): print('\n'.join('    %s %s: %s'%x for x in v[:14]))
