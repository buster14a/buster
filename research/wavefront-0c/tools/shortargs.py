#!/usr/bin/env python3
# shortargs.py: Pin's argument limit is below musl's 1,336 paths. Copies musl/src to /dev/shm/ma, links the corpus as /dev/shm/L/c, and writes
# $WF_SCRATCH/args_rel/mF.{flags,units}: the same batch with short names, for pm.sh.
import os,shutil
S=os.environ['WF_SCRATCH']; C=S+'/inputs/corpus'; src=C+'/libc/musl/src/'
shutil.rmtree('/dev/shm/ma',ignore_errors=True); shutil.copytree(src,'/dev/shm/ma',symlinks=True)
os.makedirs('/dev/shm/L',exist_ok=True); os.makedirs(S+'/args_rel',exist_ok=True)
if os.path.lexists('/dev/shm/L/c'): os.remove('/dev/shm/L/c')
os.symlink(C,'/dev/shm/L/c')
f=open(S+'/args/musl1336.flags','rb').read().replace(C.encode(),b'/dev/shm/L/c'); u=open(S+'/args/musl1336.units','rb').read().split(b'\0')[:-1]
assert all(x.startswith(src.encode()) for x in u)
open(S+'/args_rel/mF.flags','wb').write(f); open(S+'/args_rel/mF.units','wb').write(b''.join(x[len(src):]+b'\0' for x in u))
print('short names for',len(u),'units')
