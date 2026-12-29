import sys,os,subprocess; W='/root/wf0c'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); import spmu
b,c=sys.argv[1:3]; fl,un,cwd=spmu.args(c); d='/dev/shm/rec'; os.makedirs(d,exist_ok=True); o='/dev/shm/%s.%s.bt'%(b,c)
r=subprocess.run([W+'/sde/pinkit/pin','-t',W+'/pin/obj-intel64/btrace.so','-o',o,'--',W+'/bin/%s/buster-cc'%b]+fl+un+(['-o',d+'/o.o'] if cwd else []),cwd=cwd or d,capture_output=True); print(r.returncode,os.path.getsize(o)>>20,'MB')
