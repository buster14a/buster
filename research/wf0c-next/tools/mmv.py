import os,sys,subprocess
W=os.environ['WF_SCRATCH']; b=W+'/bin/mmv/buster-cc'
for c in sys.argv[1:]:
    r=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in r('flags').split(b'\0')[:-1]]; un=[x.decode() for x in r('units').split(b'\0')[:-1]]; cwd=r('cwd').decode()
    e=subprocess.run([b]+fl+un[:1]+['-o','/dev/shm/mm.o'],cwd=cwd or '/dev/shm',capture_output=True,text=True).stderr
    R=sorted((tuple(map(int,l.split())) for l in e.split('\n') if l.count(' ')==2 and l.replace(' ','').isdigit()),key=lambda x:-x[1])
    print(c,'%.2f MB copied by these'%(sum(x[1] for x in R)/1e6))
    q=subprocess.run(['llvm-symbolizer','--obj='+b,'-f','-s']+[hex(x[0]-1) for x in R[:14]],capture_output=True,text=True).stdout.strip().split('\n\n')
    for x,s in zip(R[:14],q):
        l=s.split('\n'); print('  %8.1f KB in %6d calls  %s %s  <- %s'%(x[1]/1e3,x[2],l[0].replace('wf_',''),l[1],l[-2].replace('wf_','') if len(l)>2 else ''))
