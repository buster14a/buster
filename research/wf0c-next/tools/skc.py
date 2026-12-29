import os,sys,subprocess,re
W=os.environ['WF_SCRATCH']
for c in sys.argv[1:]:
    r=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in r('flags').split(b'\0')[:-1]]; un=[x.decode() for x in r('units').split(b'\0')[:-1]]; cwd=r('cwd').decode()
    T=[0]*11
    for u in (un[:1] if len(un)<2 else un[::max(1,len(un)//20)]):
        e=subprocess.run([W+'/bin/skc/buster-cc']+fl+[u,'-o','/dev/shm/sk.o'],cwd=cwd or '/dev/shm',capture_output=True,text=True).stderr
        m=re.search(r'SK (.*)',e)
        if m: T=[a+int(b) for a,b in zip(T,m.group(1).split())]
    n=max(T[0],1); print('%-9s %6d directives: no star %.2f; stars without delimiter %.2f (reach <=64 %.2f, <=128 %.2f, more %.2f); delimiter within 64 %.2f, 128 %.2f, 256 %.2f, more %.2f; settled within 64: %.2f'%((c,T[0])+tuple(x/n for x in T[1:])))
