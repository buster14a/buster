#!/usr/bin/env bash
# eval.sh NAME...: ratios to B of exact instructions, modelled mispredictions and L1I misses, taken branches and modelled cycles. ROWS=corpus[/each:N]...
W=${WF0C:?}; T=$(cd "$(dirname "$0")/../tools" && pwd); mkdir -p $W/ev; ROWS=${ROWS:-ctest220 lua33 shell sqlite3 lnk ctest220/each:14 musl1336/each:14}
one() { local n=$1 r=$2 c=${2%%/*} m=batch o; [ $c = $r ] || m=${r#*/}; o=$W/ev/$n.$c.${m%%:*}; [ -s $o ] && [ $o -nt $W/bin/$n/buster-cc ] && return
  SPMU_ARGS=$W/args python3 -I $W/spmu2.py run $W/bin/$n/buster-cc $c $o $m || echo "$n $r failed"
  mapfile -d '' -t FL < $W/args/$c.flags; mapfile -d '' -t U < $W/args/$c.units; local d=$(cat $W/args/$c.cwd); [ -n "$d" ] || { d=/dev/shm/ev.$n.$c.${m%%:*}; mkdir -p $d; }; cd $d; rm -f $o.e
  local P="$W/sde/pinkit/pin -t $W/pin/obj-intel64/edges.so -o $o.e"; if [ $m = batch ]; then $P -- $W/bin/$n/buster-cc "${FL[@]}" "${U[@]}" > /dev/null 2>&1; else local k=$(( ${#U[@]} / ${m#*:} )); for ((i = 0; i < ${#U[@]}; i += k)); do $P -- $W/bin/$n/buster-cc "${FL[@]}" "${U[i]}" > /dev/null 2>&1; done; fi; }
export -f one; export W T; for r in $ROWS; do for n in ${BASE:-B} "$@"; do echo "$n $r"; done; done | xargs -P4 -L1 bash -c 'one $0 $1'
python3 -I - $W "$ROWS" "$@" <<'PY'
import sys,math,os
sys.path.insert(0,os.environ['T'])
W,rows,*ns=sys.argv[1:]
def L(n,r):
    c,_,m=r.partition('/'); o=f'{W}/ev/{n}.{c}.{(m or "batch").split(":")[0]}'; t=[0,0,0]
    for l in open(o):
        a,k,nl,nst,c,bm,im,dm,l2=l.split(); t[0]+=int(k)*int(c); t[1]+=int(bm); t[2]+=int(im)
    tk=0
    for l in open(o+'.e'):
        f,g,c=l.split(); d=int(g,16)-int(f,16)
        tk+=0 if d in (2,6,3) else int(c)
    return t+[tk,t[0]*.17+t[1]*26+t[2]*8]
print('%-22s'%'row'+' '.join('%-38s'%n for n in ns)); G={n:[0]*5 for n in ns}
print('%-22s'%''+' '.join('%-38s'%'ins    misp   l1i    taken  model' for n in ns))
for r in rows.split():
    b=L(os.environ.get('BASE','B'),r); s='%-22s'%r
    for n in ns:
        v=L(n,r); q=[v[i]/b[i] for i in range(5)]; s+=' '.join('%.4f'%x for x in q)+'     '
        for i in range(5): G[n][i]+=math.log(q[i])
    print(s)
print('%-22s'%'geomean'+'     '.join(' '.join('%.4f'%math.exp(x/len(rows.split())) for x in G[n]) for n in ns))
PY
