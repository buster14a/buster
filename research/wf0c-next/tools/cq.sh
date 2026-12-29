#!/bin/bash
# cq.sh BASE NEW...: counts shell, sqlite3, Lua files, musl files and c-testsuite files (one process each) and prints how each NEW differs from BASE
. /root/w.env; b=$1; shift
run() { n=$1; c=$2; o=$W/out/$n.q.$c; [ "$n" = "$3" ] && [ -s "$o" ] && exit 0; case $c in lua33) m=each:12;; musl1336) m=each:24;; ctest220) m=each:44;; *) m=batch;; esac; timeout 110 python3 $W/tools/spmu.py run $W/bin/$n/buster-cc $c $o $m; }
export -f run; export W WF_SCRATCH
for n in $b $*; do for c in ${ROWS:-shell sqlite3 lua33 musl1336 ctest220}; do echo "$n $c $b"; done; done | xargs -P 4 -L 1 bash -c 'run $0 $1 $2'
for n in $*; do for c in ${ROWS:-shell sqlite3 lua33 musl1336 ctest220}; do python3 - $b $n $c <<'E'
import sys,os,importlib.util
W=os.environ['WF_SCRATCH']; sp=importlib.util.spec_from_file_location('spmu',W+'/tools/spmu.py'); m=importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
b,n,c=sys.argv[1:]; f,t=m.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.q.{c}'); g,u=m.load(f'{W}/bin/{n}/buster-cc',f'{W}/out/{n}.q.{c}')
P=lambda v:0.19*v[0]+43*v[4]
D=sorted(((P(g.get(k,[0]*8))-P(f.get(k,[0]*8)),k) for k in set(f)|set(g)),key=lambda x:-abs(x[0]))[:5]
print('%-8s %-9s %7.2f Mcy %+.2f%%, ins %+.2f%%, misp %+.2f%% | '%(n,c,P(u)/1e6,100*(P(u)/P(t)-1),100*(u[0]/t[0]-1),100*(u[4]/t[4]-1))+', '.join('%s %+.0fK'%(k.replace('wf_','')[:26],d/1e3) for d,k in D))
E
done; done
