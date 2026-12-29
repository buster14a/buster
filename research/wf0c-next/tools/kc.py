import subprocess,struct,collections
W='/root/w'; K='lines define endif else include ifdef ifndef if undef other cmt cmt_bytes skips skip_bytes skip_hashes skip_cmts late_runs late_defines short text'.split()
print('%-9s'%'a unit',' '.join('%7s'%k[:7] for k in K))
for c,st in (('lua33',1),('musl1336',12),('ctest220',5),('shell',0),('sqlite3',0),('radbin',0),('lnk',0),('raddbg',0)):
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read(); fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or None
    un=un[::st] if st else un[:1]; S=[0]*32; n=0
    for u in un:
        r=subprocess.run([W+'/bin/kc/buster-cc']+fl+[u,'-o','/dev/shm/ob/k.o'],capture_output=True,cwd=cwd)
        if len(r.stderr)>=256: v=struct.unpack('<32Q',r.stderr[-256:]); n+=1; S=[a+b for a,b in zip(S,v)]
    print('%-9s'%c,' '.join('%7.0f'%(S[i]/max(1,n)) for i in range(len(K))),n)
