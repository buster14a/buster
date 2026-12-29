#!/usr/bin/env bash
# events.sh OUTDIR ARM SECONDS ROW...: what goes wrong in ARM's user code by address, over each row on CPU 2: mispredicted branches, loads that no store could forward to,
# L1I misses, and loads that L2 didn't have. Lines "event count address" for rl.py, each count times its period
D=/dev/shm/claude-wf0c-next; O=$D/$1; ARM=$2; S=$3; shift 3; mkdir -p $O $D/out; cd $D/out
E='cpu/event=0xc3,umask=0x0,period=5003,name=misp/u,cpu/event=0x24,umask=0x2,period=2003,name=stli/u,cpu/event=0x18e,umask=0x18,period=5003,name=imiss/u,cpu/event=0x43,umask=0x1e,period=2003,name=l3/u'
for r in "$@"; do n=${r/:/_}; perf record -q -a -C 2 -e "$E" -o $O/$n.data -- env COLD_NO_COUNTERS=1 ../tools/cold ../args $S 100000 2 $r $ARM=$D/bin/$ARM > $O/$n.runs 2> $O/$n.err; done
for r in "$@"; do n=${r/:/_}; (perf script -i $O/$n.data -F comm,event,ip 2>> $O/$n.err | grep -v "^ *\(cold\|perf\|env\|swapper\)" | awk '{c[$(NF-1) " " $NF]++} END {for (a in c) { split(a, q, " "); print q[1], c[a], q[2] }}' > $O/$n.ev) & done; wait; rm -f $O/*.data; wc -l $O/*.ev; tail -2 $O/*.err
