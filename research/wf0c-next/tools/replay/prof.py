import subprocess,sys
b,row,fn=sys.argv[1:4]; mn=int(sys.argv[4]) if len(sys.argv)>4 else 300; g='/root/wf0c/bin/%sg/buster-cc'%b
s=[l.split() for l in subprocess.run(['nm','-S',g],capture_output=True,text=True).stdout.split('\n') if l.endswith(' '+fn)][0]; lo=int(s[0],16); hi=lo+int(s[1],16)
R=[l.split() for l in subprocess.run(['/root/wf0c/sim/prof','/dev/shm/%s.%s.bt'%(b,row),'%x'%lo,'%x'%hi],capture_output=True,text=True).stdout.split('\n') if l]
L=subprocess.run(['llvm-symbolizer','--obj='+g,'--output-style=GNU','-f','--no-inlines'] ,input='\n'.join('0x'+r[0] for r in R),capture_output=True,text=True).stdout.split('\n')
import os; src={}
def text(p):
    f,n=p.rsplit(':',1); n=n.split()[0]
    if f not in src:
        try: src[f]=open(f).read().split('\n')
        except OSError: src[f]=[]
    try: return os.path.basename(f)+':'+n+' '+src[f][int(n)-1].strip()[:110]
    except Exception: return p
for i,r in enumerate(R):
    if int(r[1])>=mn: print('%s n %6.1fK taken %3d%% misp %6.2fK  %s'%(r[0],int(r[1])/1e3,100*int(r[2])/int(r[1]),int(r[3])/1e3,text(L[2*i+1])))
