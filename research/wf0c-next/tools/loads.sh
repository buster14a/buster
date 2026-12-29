#!/usr/bin/env bash
# loads.sh OUTDIR ARM SECONDS ROW...: user cycles in which nothing retires because the oldest instruction is a load that isn't complete (load), or another one (wait), or
# because there is none (empty), by address; and the loads that came from beyond L2 (l3). Lines "event count address"
D=/dev/shm/claude-wf0c-next; O=$D/$1; ARM=$2; S=$3; shift 3; mkdir -p $O $D/out; cd $D/out
E='cpu/event=0xd6,umask=0xa2,period=20011,name=load/u,cpu/event=0xd6,umask=0x02,period=40009,name=wait/u,cpu/event=0xd6,umask=0x01,period=20011,name=empty/u,cpu/event=0x43,umask=0x1e,period=2003,name=l3/u,cycles:u'
for r in "$@"; do n=${r/:/_}; perf record -q -a -C 2 -e "$E" -c 100003 -o $O/$n.data -- env COLD_NO_COUNTERS=1 ../tools/cold ../args $S 100000 2 $r $ARM=$D/bin/$ARM > $O/$n.runs 2> $O/$n.err; done
for r in "$@"; do n=${r/:/_}; (perf script -i $O/$n.data -F comm,event,ip 2>> $O/$n.err | grep -v "^ *\(cold\|perf\|env\|swapper\)" | awk '{c[$(NF-1) " " $NF]++} END {for (a in c) { split(a, q, " "); print q[1], c[a], q[2] }}' > $O/$n.ev) & done; wait; rm -f $O/*.data; wc -l $O/*.ev; cut -d' ' -f1 $O/$n.ev | sort | uniq -c; tail -2 $O/*.err
