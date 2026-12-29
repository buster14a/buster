#!/usr/bin/env bash
# bolt.sh TREE NAME: buster-cc of TREE laid out by BOLT from exact edge counts of small processes and batches; the bound of what code layout can give
W=${WF0C:?setup.sh}; T=$1; N=$2; cd $W; mkdir -p bolt; B=$(ls -d ${XDG_CACHE_HOME:-$HOME/.cache}/buster/toolchain/*/llvm-*/bin | head -1)
if [ ! -f bolt/$N.rel ]; then ( cd $T; mapfile -d '' -t H < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags 2>/dev/null); F=$(sed -n "s/^buster-cc compile //p" src/buster/app/drivers.flags); L=$(sed -n "s/^buster-cc link //p" src/buster/app/drivers.flags); $B/clang "${H[@]}" $F -Isrc src/buster/app/cc.c -o $W/bolt/$N.rel $L -Wl,--emit-relocs ) || exit 1; fi
P="$W/sde/pinkit/pin -t $W/pin/obj-intel64/edges.so"
run() { local c=$1 k=$2 o=$W/bolt/$N.e.$1.$2; mapfile -d '' -t FL < args/$c.flags; mapfile -d '' -t U < args/$c.units; local d=$(cat args/$c.cwd); [ -n "$d" ] || d=/dev/shm/bolt.$c.$k; mkdir -p $d; cd $d
  if [ $k = batch ]; then $P -o $o -- $W/bolt/$N.rel "${FL[@]}" "${U[@]}" > /dev/null 2>&1; else for ((i = 3; i < ${#U[@]}; i += k)); do $P -o $o -- $W/bolt/$N.rel "${FL[@]}" "${U[i]}" > /dev/null 2>&1; done; fi; cd $W; }
if [ ! -f bolt/$N.e.radbin.batch ]; then run ctest220 16 & run musl1336 90 & run lua33 5 & run lua33 batch & wait; run ctest220 batch & run shell batch & run radbin batch & wait; fi
python3 -I - $W/bolt/$N.rel $W/bolt/$N.fdata $W/bolt/$N.e.* <<'PY'
import sys,subprocess,bisect,collections
b,out,*fs=sys.argv[1:]; S=[]
for l in subprocess.run(['nm','-n','-S','--defined-only',b],capture_output=True,text=True).stdout.split('\n'):
    p=l.split()
    if len(p)==4 and p[2] in 'tTwW': S.append((int(p[0],16),int(p[1],16),p[3]+('/1' if p[2] in 'tw' else '')))
A=[s[0] for s in S]; dup=collections.Counter(s[2] for s in S)
def sym(a):
    i=bisect.bisect_right(A,a)-1
    return (S[i][2],a-S[i][0]) if i>=0 and a<S[i][0]+max(1,S[i][1]) and dup[S[i][2]]==1 else None
E=collections.Counter(); tot=[]
for f in fs:
    L=[l.split() for l in open(f)]; t=sum(int(x[2]) for x in L) or 1; tot.append(t)
    for x in L: E[(int(x[0],16),int(x[1],16))]+=int(x[2])*1e8/t   # every run weighs the same
with open(out,'w') as o:
    for (f,t),c in E.items():
        u,v=sym(f),sym(t)
        if u and v and c>=1: o.write(f'1 {u[0]} {u[1]:x} 1 {v[0]} {v[1]:x} 0 {int(c)}\n')
print(len(E),'edges of',len(fs),'runs')
PY
/usr/lib/llvm-23/bin/llvm-bolt bolt/$N.rel -o bin/$N.bolt -data=bolt/$N.fdata -reorder-blocks=ext-tsp -reorder-functions=cdsort -split-functions -split-all-cold -dyno-stats > bolt/$N.log 2>&1; tail -3 bolt/$N.log; grep -iE "taken branches|profile|stale|hot text|functions" bolt/$N.log | head -14; ls -la bin/$N.bolt
