import subprocess,os,collections,sys,re
W=os.environ['WF_SCRATCH']
for a in sys.argv[2:]:
    c,_,n=a.partition(':'); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '/'
    C=collections.Counter(); k=0
    U=un[::int(n)] if n else un[:1]
    for u in U:
        r=subprocess.run([f'{W}/bin/{sys.argv[1]}/buster-cc']+fl+[u,'-o','/dev/shm/ifs.o'],capture_output=True,cwd=cwd).stderr.decode('latin-1')
        for x in r.split('IFSLOW ')[1:]: C[' '.join(x.split())[:150]]+=1
    print(c,len(U),'files, %d slow conditions, %.1f a file, %d texts'%(sum(C.values()),sum(C.values())/len(U),len(C)))
    for x,k in C.most_common(int(os.environ.get('TOP','25'))): print('  %5d %s'%(k,x))
